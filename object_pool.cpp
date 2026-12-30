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

// Fixed-size object pool for a single type T.
//
// One pre-allocated buffer is split into equal slots of sizeof(T). Slots are handed out
// and taken back one at a time, in any order, through an intrusive free list:
// - Every free slot stores, in its own first bytes, the address of the next free slot.
//   The last free slot stores nullptr. free_list_head points to the first free slot.
// - allocate() pops the head: it reads the next address out of the slot, then copies the
//   object over it. deallocate() pushes the slot back: it writes the current head into
//   the slot and makes the slot the new head (last in, first out).
// - The list lives inside the free slots themselves, so it costs no extra memory, but a
//   slot must be at least sizeof(byte*) bytes to hold the link.
// - T must be trivially copyable and trivially destructible: objects are copied in with
//   memcpy and no destructor is ever run.
//
// Why the buffer is allocated with alignof(T):
// - T can be over-aligned. ParsedOptionTicker is alignas(32), which promises the compiler
//   that every ticker starts at an address that is a multiple of 32. The compiler may rely on
//   that promise, for example by using aligned 32-byte SIMD loads to copy the struct.
// - Plain new[] (and make_unique / make_unique_for_overwrite<byte[]>) only guarantees
//   __STDCPP_DEFAULT_NEW_ALIGNMENT__, which is 16 bytes with GCC/clang on x86-64 and arm64.
//   It does not know a T will be stored in the buffer, so the first slot could start
//   16 bytes off a 32-byte boundary.
// - Every slot is base + k * sizeof(T), so a misaligned base makes every slot misaligned.
//   Using such an object is undefined behaviour: aligned SIMD loads can crash, and tickers
//   can straddle two cache lines, which defeats the point of alignas(32).
// - Fix: allocate with the aligned ::operator new[](size, align_val_t) so the base is
//   aligned to alignof(T). Because sizeof(T) is always a multiple of alignof(T), every
//   following slot is aligned too. Memory from the aligned operator new[] must be freed
//   with the matching aligned operator delete[], hence the custom AlignedDelete.
template<typename T>
byte* ObjectPool<T>::pop_free_slot() {
    byte* current_free_head = free_list_head;

    // Pop the head of the free list: the head slot stores the address of the
    // next free slot, which becomes the new head. Returns nullptr when the
    // pool is full.
    if (free_list_head != nullptr) {
        memcpy(&free_list_head, current_free_head, sizeof(byte*));
    }
    return current_free_head;
}

template<typename T>
ObjectPool<T>::ObjectPool(size_t num_slots):
buffer_size_bytes {num_slots * sizeof(T)},
    num_slots {num_slots},
    buffer{static_cast<byte*>(::operator new[](buffer_size_bytes, kAlignment))}
{
    reset();
}

template<typename T>
expected<T*, errc> ObjectPool<T>::allocate(const T& value){
    byte* free_slot = pop_free_slot();

    cout << format("Free slot: {}\n", static_cast<void*>(free_slot));

    if ( (free_slot == nullptr)  || (free_slot + sizeof(T) > buffer.get() + buffer_size_bytes )) {
        return unexpected(errc::not_enough_memory);
    }

    memcpy(free_slot, &value, sizeof(T));
    return reinterpret_cast<T*>(free_slot);
};

template<typename T>
expected<void, errc> ObjectPool<T>::deallocate(T* const ptr) {
    byte* slot = reinterpret_cast<byte*>(ptr);
    cout << format("Address to be deallocated: {}\n", static_cast<void*>(slot));

    // Reject pointers outside the pool's buffer.
    if (slot < buffer.get() || slot + sizeof(T) > buffer.get() + buffer_size_bytes ) {
        return unexpected(errc::bad_address);
    }

    // Reject pointers inside the buffer that don't start a slot.
    if ((slot - buffer.get()) % sizeof(T) != 0) {
        return unexpected(errc::invalid_argument);
    }
    cout << format("Next free slot: {}\n", static_cast<void*>(free_list_head));

    memcpy(slot, &free_list_head, sizeof(byte*));
    free_list_head = slot;
    return {};
}

template<typename T>
// Returns every slot to the pool by rebuilding the free list from scratch:
// each slot stores the address of the next slot, the last one stores nullptr.
// A plain "free_list_head = buffer.get()" is not enough, because allocated slots have
// their link overwritten by object data and freed slots are linked in free order.
//
// Warning: any pointer previously returned by allocate() becomes dangling after
// this call. Its slot is back on the free list and will be handed out again.
void ObjectPool<T>::reset() {
    free_list_head = buffer.get();

    for (size_t i {0}; i < num_slots; ++i) {
        byte* current_slot = free_list_head + (i * sizeof(T));

        byte* next_slot {nullptr};
        if (current_slot + sizeof(T) < free_list_head + buffer_size_bytes) {
            next_slot = current_slot + sizeof(T);
        }

        // Store the address of the next slot as value in the current slot.
        memcpy(current_slot, &next_slot, sizeof(byte*));

        void* stored_ptr {nullptr};
        memcpy(&stored_ptr, current_slot, sizeof(stored_ptr));
        cout << format("idx: {}, own address: {}, address stored: {}\n", i, static_cast<void*>(current_slot), stored_ptr);
    }
};


array<ParsedOptionTicker*, kNumTickers> add_tickers(const array<string, kNumTickers>& raw_tickers, ObjectPool<ParsedOptionTicker>& pool) {
    array<ParsedOptionTicker*, kNumTickers> slots {};

    for (auto [idx, raw_ticker]: std::views::enumerate(raw_tickers)) {
        ParsedOptionTicker parsed_ticker {raw_ticker};
        expected<ParsedOptionTicker*, errc> res = pool.allocate(parsed_ticker);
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
