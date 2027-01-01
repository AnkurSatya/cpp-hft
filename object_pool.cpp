#include "parsed_ticker.h"
#include "object_pool.h"
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <system_error>
#include <string>
#include <ranges>

using namespace std;

// Global compile-time constant
constexpr std::size_t kNumTickers = 3;

array<ParsedOptionTicker*, kNumTickers> add_tickers(const array<string, kNumTickers>& raw_tickers, ObjectPool<ParsedOptionTicker>& pool) {
    array<ParsedOptionTicker*, kNumTickers> slots {};

    for (auto [idx, raw_ticker]: std::views::enumerate(raw_tickers)) {
        ParsedOptionTicker parsed_ticker {raw_ticker};
        expected<ParsedOptionTicker*, errc> res = pool.allocate(&parsed_ticker);
        if (!res) {
            cout << format("Failed to allocate ticker: {}\n :{}", raw_ticker, make_error_code(res.error()).message() );
            slots[idx] = nullptr;
            continue;
        }
        res.value()->print();
        slots[idx] = res.value();
        cout << endl;
    }
    return slots;
}

int main() {
    ObjectPool<ParsedOptionTicker> pool {kNumTickers};

    array<string, kNumTickers> raw_tickers {"NASDAQ:AAPL:20261111:CALL:252500", "CBOE:AAPL:20261226:PUT:456300", "NYSE:GGL:20261226:PUT:989876"};

    // Allocate all tickers
    array<ParsedOptionTicker*, kNumTickers> slots = add_tickers(raw_tickers, pool);

    // Deallocate all tickers
    for (auto slot: slots) {
        auto dealloc_res = pool.deallocate(slot);
        if (!dealloc_res) {
            cout << format("Failed to deallocate ticker: {}\n", make_error_code(dealloc_res.error()).message());
            continue;
        }
    }

    // Allocate all tickers again
    array<ParsedOptionTicker*, kNumTickers> _ = add_tickers(raw_tickers, pool);

    cout << "Resetting the pool ..." << endl;
    pool.reset();

    return 0;
}


// ToDo:
// 1. No way for the caller to know if ParsedOptionTicker construction failed. Fix it.
// 2. Use emplace() to store ticker directly into the pool instead of creating it first and then memcyping.
