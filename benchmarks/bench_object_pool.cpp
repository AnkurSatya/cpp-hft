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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <numeric>
#include <string>
#include <sys/types.h>
#include <vector>
#include <benchmark/benchmark.h>
#include <cstdint>
#include <numeric>
#include <random>
#include <optional>
#include <fstream>
#include <iostream>
#include "object_pool.h"
#include "parsed_ticker.h"

using namespace std;

enum class BenchmarkTemplate: uint8_t {
    Malloc,
    ObjectPool,
};

expected<vector<ParsedOptionTicker>, errc> generate_parsed_tickers_data(const string& path) {
    ifstream data_file {path};
    if (!data_file) {
        std::error_code ec {errno, std::generic_category()};
        std::cerr << std::format("Error opening tickers file {}: {}\n", path, ec.message());
        return std::unexpected(std::errc::io_error);
    }

    vector<ParsedOptionTicker> data {};
    string raw_ticker;
    while (getline(data_file, raw_ticker)) {
        data.push_back(ParsedOptionTicker {raw_ticker});
    }
    return data;
}

// static void BM_allocate(benchmark::State& state, size_t num_bytes, optional<int32_t> seed = nullopt) {
//     // Setup outside of 'for (auto _ : state)' is not benchmarked.
//     vector<int32_t> data (bytes_to_num_elements<int32_t>(num_bytes), 1);

//     if (seed){
//         vector<size_t> indices(data.size());
//         iota(indices.begin(), indices.end(), 0);
//         std::mt19937_64 rng(seed.value());
//         shuffle(indices.begin(), indices.end(), rng);

//         for (auto _ : state){
//             int32_t total = sum_vector_random_access(data, indices);
//             benchmark::DoNotOptimize(total);
//             benchmark::ClobberMemory();
//         }
//     }
//     else{
//         for (auto _ : state){
//             int32_t total = sum_vector_inorder_access(data);
//             benchmark::DoNotOptimize(total);
//             benchmark::ClobberMemory();
//         }
//     }

//     // Could be different from num_bytes because if num_bytes is not a multiple of sizeof(T), then
//     // the vector 'data' size would not be num_bytes.
//     const size_t bytes_per_iter = data.size() * sizeof(int32_t);
//     const size_t total_bytes = static_cast<size_t>(state.iterations()) * bytes_per_iter ;// Sum of data across all iterations
//     state.SetBytesProcessed(static_cast<ssize_t>(total_bytes));

//     // Explicit byte counters printed in the output
//     state.counters["Bytes/iter"] = static_cast<double>(bytes_per_iter);
//     state.counters["TotalBytes"] = total_bytes;
// }

// static void BM_deallocate(benchmark::State& state, optional<int32_t> seed = nullopt) {}
// static void BM_churn(benchmark::State& state, optional<int32_t> seed = nullopt) {}


int main() {
    string path {"benchmarks/data/tickers_1024.txt"};
    auto data = generate_parsed_tickers_data(path);
    if (!data) {
        make_error_code(data.error()).message();
        return 1;
    }
    return 0;
}
