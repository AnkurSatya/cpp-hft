// Benchmarking
// Setup:
// 0. Remove the cout calls before benchmarking
// 1. Parse all input tickers into a std::vector<ParsedOptionTicker> before timing, so parsing
//    cost stays out of the measurements. Validate the inputs first: a failed parse leaves a
//    ticker with garbage fields.
// 2. Pre-generate the random indices for the churn steps from a fixed seed, so the baseline
//    and the pool free exactly the same objects in the same order.
// 3. Keep live objects in a std::vector<ParsedOptionTicker*> of size N, created before
//    timing. A churn step frees live[i] and stores the new pointer back in live[i], so the
//    vector never grows or shifts inside the timed region.
// 4. Record per-operation latencies into a buffer allocated before the timed loop.
// 5. Time only the allocator calls, measured separately for allocate(), deallocate() and
//    the churn workload (free a random live object, then allocate a new one).
// 6. Report p50, p99, p99.9 and max. Run at least 10^6 operations so p99.9 rests on about
//    1,000 samples. Pin to one core and pass results to benchmark::DoNotOptimize.
//
// Why we are using less number of tickers
// The timed loop cycles through a small set of M distinct tickers (source[k % M], for
// example M = 1024) instead of 10^6 unique ones. 1024 x 32 bytes = 32 KB fits in L1/L2, so
// reading the source is cheap and costs the same on every operation. A huge source array
// would add cache misses of its own, which show up as noise in the p99/p99.9 tail we are
// trying to measure. Which ticker is copied doesn't matter to the allocator.
//
// Baseline:
// 1. The same workload with plain new/delete per object (glibc malloc/free), which is what
//    the code would use without a pool. The intrusive free-list pool is the improvement
//    measured against it.
//    - allocate:   new ParsedOptionTicker(source[k])  vs  pool.allocate(source[k])
//                  Both copy the same 32 bytes, so the difference is malloc vs a free-list pop.
//                  Never time new ParsedOptionTicker(raw_string): that would time the parser.
//    - deallocate: delete ptr (free()) vs pool.deallocate(ptr) (free-list push).
//    Everything else stays identical: N, seed, index sequence, compiler flags, core pinning.
//
// Intrusive free-list:
// 1. The variant under test: ObjectPool<ParsedOptionTicker> from object_pool.cpp.
//    - One buffer allocated once with aligned operator new[], split into 32-byte slots.
//    - The free list is pre-linked: the constructor (and reset()) writes into every slot the
//      address of the next one. Construction is not timed; it also pre-touches every page,
//      so no page fault lands in the timed region.
//    - allocate():   pop the free-list head (read one pointer), then memcpy the ticker in.
//    - deallocate(): range and slot-boundary checks, then push the slot back (LIFO).
//    - No malloc/free calls after construction.
// 2. Size the pool to the number of objects live at the same time (N for churn, the number
//    of allocations for the allocate benchmark).
// 3. Remove the debug cout calls in allocate(), deallocate() and reset() before benchmarking.
//    They cost microseconds and would be the only thing measured.
//
// Benchmarked operations (run identically for the baseline and the pool):
// 1. allocate
//    Start from an empty pool / fresh process. Allocate N objects in a row, copying from
//    source[k % M], and time each call. Shows the raw cost of getting a slot; this is close
//    to best case for both (malloc carves fresh memory, the pool walks pre-linked slots).
// 2. deallocate
//    Start with N live objects (allocation not timed). Free all of them in the pre-generated
//    random order and time each call: free() vs the free-list push.
// 3. Churn workload (main result)
//    Fill N live objects (not timed). Then, for each of S >= 10^6 steps: free live[idx[s]],
//    allocate a new object from source[s % M], store it in live[idx[s]]. Time the free and
//    the allocate separately, plus the pair. Random frees scatter malloc's free blocks and
//    the pool's free list across memory, so this is where tail differences show.
//    Free the remaining live objects after timing.
// For 1 and 2, repeat the run with a fresh pool / heap until there are >= 10^6 samples.
//
//
// Further improvements:
// 1. Use emplace() to store ticker directly into the pool instead of creating it first and then memcyping.
// 2. Compare the intrusive free-list to an implementation based on std::pmr::unsynchronized_pool_resource

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>
#include <benchmark/benchmark.h>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <filesystem>
#include "object_pool.h"
#include "parsed_ticker.h"

#include <chrono>
# if defined (__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

using namespace std;

constexpr string_view kDataFilepath{"benchmarks/data/tickers_1024.txt"};
constexpr size_t kSamples = 1 << 23;

struct MallocAllocator {
    explicit MallocAllocator(size_t capacity) {}
    ParsedOptionTicker* allocate(const ParsedOptionTicker* t) {
        return new ParsedOptionTicker(*t);
    }
    void deallocate(ParsedOptionTicker* t);
    void reset_all(const vector<ParsedOptionTicker*> &v) {
        for (auto* p: v) {
            delete(p);
        }
    };
};

struct PoolAllocator {
    ObjectPool<ParsedOptionTicker> pool;

    explicit PoolAllocator(size_t capacity):
        pool {ObjectPool<ParsedOptionTicker>(capacity)}
    {}
    ParsedOptionTicker* allocate(const ParsedOptionTicker* t) {
        auto allocate_result = pool.allocate(t);
        if (!allocate_result){
            cerr << format("Failed to allocate ticker :{} \n", make_error_code(allocate_result.error()).message());
            exit(1);
        }
        return *allocate_result;
    };
    void deallocate(ParsedOptionTicker* t);
    void reset_all(const vector<ParsedOptionTicker*>& v) {
        pool.reset();
    }

};

expected<vector<ParsedOptionTicker>, errc> generate_parsed_tickers_data() {
    ifstream data_file {filesystem::path(kDataFilepath)};
    if (!data_file) {
        std::error_code ec {errno, std::generic_category()};
        std::cerr << std::format("Error opening tickers file {}: {}\n", kDataFilepath, ec.message());
        return std::unexpected(std::errc::io_error);
    }

    vector<ParsedOptionTicker> data {};
    string raw_ticker;
    while (getline(data_file, raw_ticker)) {
        data.push_back(ParsedOptionTicker {raw_ticker});
    }
    return data;
}

#if defined(__x86_64__) || defined(_M_X64)
// Read the TSC before the timed code: lfence waits for earlier instructions,
// the second lfence keeps the timed code from starting before the read.
inline uint64_t timer_start() {
    _mm_lfence();
    const uint64_t t = __rdtsc();
    _mm_lfence();
    return t;
}
// Read the TSC after the timed code: rdtscp waits until all earlier
// instructions have executed; lfence keeps later code from starting early.
inline uint64_t timer_stop() {
    unsigned int aux;
    const uint64_t t = __rdtscp(&aux);
    _mm_lfence();
    return t;
}

// Convert tsc to nanoseconds
inline double tsc_ticks_per_ns() {
    using namespace std::chrono;
    const auto c0 = steady_clock::now();
    const uint64_t t0 = __rdtsc();
    while (steady_clock::now() - c0 < milliseconds(200)) {}   // spin ~200 ms
    const auto c1 = steady_clock::now();
    const uint64_t t1 = __rdtsc();
    return static_cast<double>(t1 - t0) / duration_cast<nanoseconds>(c1 - c0).count();
}

#else
inline uint64_t timer_now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline uint64_t timer_start() { return timer_now_ns(); }
inline uint64_t timer_stop()  { return timer_now_ns(); }

inline double tsc_ticks_per_ns() {return 1.0; }
#endif


template<typename Alloc>
static void BM_allocate(benchmark::State& state) {
    // Setup outside of 'for (auto _ : state)' is not benchmarked.
    auto parsed_tickers_result = generate_parsed_tickers_data();
    if (!parsed_tickers_result) {
        cerr << format("Failed to generate parsed tickers data: {}\n", make_error_code(parsed_tickers_result.error()).message());
        return;
    }

    size_t num_objects = state.range(0);
    size_t num_batches = kSamples/num_objects;
    size_t true_total_samples = num_objects * num_batches;

    vector<ParsedOptionTicker>& data {parsed_tickers_result.value()};
    if(num_objects < data.size()) {
        cerr << format("Num of objects that can be stored: {} should be greater than the size of data: {}\n", num_objects, data.size());
        exit(1);
    }

    if (num_objects > kSamples) {
        cerr << format("Num of objects that can be stored: {} should be less than the total number of samples: {}\n", num_objects, kSamples);
        exit(1);
    }

    Alloc allocator {num_objects};
    const double ticks_per_ns = tsc_ticks_per_ns();
    vector<ParsedOptionTicker*> live_orders (num_objects); // Initialises every element with default ptr value: nullptr

    // warm up the cache
    for (int32_t warm_up_it = 0; warm_up_it < 5; ++warm_up_it) {
        for (size_t i = 0; i < num_objects; ++i) {
            ParsedOptionTicker& obj = data[i%data.size()];
            live_orders[i] = allocator.allocate(&obj);
        }
        allocator.reset_all(live_orders);
    }

    vector<uint64_t> latencies (true_total_samples, 0);

    for (auto _: state) {
        for (size_t batch_i = 0; batch_i < num_batches; ++batch_i) {
            for (size_t obj_i = 0; obj_i < num_objects; ++obj_i) {
                ParsedOptionTicker& obj = data[obj_i%data.size()];

                const uint64_t t0 = timer_start();
                ParsedOptionTicker* p = allocator.allocate(&obj);
                const uint64_t t1 = timer_stop();

                live_orders[obj_i] = p;
                benchmark::DoNotOptimize(live_orders[obj_i]);
                latencies[(batch_i*num_objects) + obj_i] = t1-t0;
            }
            // free the alloted slots during this batch run
            allocator.reset_all(live_orders);
        }
    }

    //----Converting latency data into percentiles----

    // Cost of the timer itself: time an empty region many times.
    constexpr size_t kFloorSamples = 1 << 16;
    vector<uint64_t> floor_samples(kFloorSamples);
    for (size_t i = 0; i < kFloorSamples; ++i) {
        const uint64_t t0 = timer_start();
        const uint64_t t1 = timer_stop();
        floor_samples[i] = t1 - t0;
    }

    // Value at percentile p (0..1), using rank = ceil(p * n) - 1.
    auto percentile = [](vector<uint64_t>& v, double p) -> uint64_t {
        const size_t rank = static_cast<size_t>(std::ceil(p * v.size())) - 1;
        std::nth_element(v.begin(), v.begin() + rank, v.end());
        return v[rank];
    };

    state.counters["timer_floor_p50_ns"] = static_cast<double>(percentile(floor_samples, 0.50)) / ticks_per_ns;
    state.counters["p50_ns"]   = static_cast<double>(percentile(latencies, 0.50)) / ticks_per_ns;
    state.counters["p99_ns"]   = static_cast<double>(percentile(latencies, 0.99)) / ticks_per_ns;
    state.counters["p99.9_ns"] = static_cast<double>(percentile(latencies, 0.999)) / ticks_per_ns;
    state.counters["max_ns"]   = static_cast<double>(*std::max_element(latencies.begin(), latencies.end())) / ticks_per_ns;
    state.counters["tsc_ticks_per_ns"] = ticks_per_ns;
    state.counters["samples"]  = static_cast<double>(latencies.size());
}

// static void BM_deallocate(benchmark::State& state, optional<int32_t> seed = nullopt) {}
// static void BM_churn(benchmark::State& state, optional<int32_t> seed = nullopt) {}

BENCHMARK_TEMPLATE(BM_allocate, PoolAllocator)->Iterations(1)->Arg(1<<10)->Arg(1<<16)->Arg(1<<20);
BENCHMARK_TEMPLATE(BM_allocate, MallocAllocator)->Iterations(1)->Arg(1<<10)->Arg(1<<16)->Arg(1<<20);
BENCHMARK_MAIN();

// BENCHMARK_CAPTURE(BM_allocate<PoolAllocator>, pool_allocator, 1<<16)->Iterations(1);
// BENCHMARK_CAPTURE(BM_allocate<PoolAllocator>, pool_allocator, 1<<20)->Iterations(1);
// BENCHMARK_CAPTURE(BM_allocate<MallocAllocator>, malloc_allocator, 1<<10)->Iterations(1);
// BENCHMARK_CAPTURE(BM_allocate<MallocAllocator>, malloc_allocator, 1<<16)->Iterations(1);
// BENCHMARK_CAPTURE(BM_allocate<MallocAllocator>, malloc_allocator, 1<<20)->Iterations(1);
