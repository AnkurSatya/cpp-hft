#include "parsed_ticker.h"
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <expected>
#include <new>
#include <system_error>
#include <string>
#include <ranges>

using namespace std;

// Global compile-time constant
constexpr std::size_t kNumTickers = 3;

// Fixed-type bump arena: one pre-allocated buffer holding objects of type T back to back.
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
class Arena {
    private:
        const size_t capacity;
        const size_t max_num_objects;
        byte* free_head;
        static constexpr auto align = align_val_t{alignof(T)};
        struct AlignedDelete {
            // :: makes sure that the operatore delete[] defined in std is being called
            // and not an overloaded version created by the user.
            void operator()(byte* p) const noexcept {
                ::operator delete[](p, align);
            }
        };
        unique_ptr<byte[], AlignedDelete> arena;

        byte* get_next_slot() {
            byte* current_free_head = free_head;

            // Set the free head to the address stored to the next free slot at
            // the current free head.
            if (free_head != nullptr) {
                memcpy(&free_head, current_free_head, sizeof(byte*));
            }
            return current_free_head;
        }

    public:
        Arena(size_t num_objects):
        capacity {num_objects * sizeof(T)},
            max_num_objects {num_objects},
            arena{static_cast<byte*>(::operator new[](capacity, align))}
        {
            reset();
        }

        expected<T*, errc> allocate(const T& parsed_ticker){
            size_t allocate_object_size = sizeof(parsed_ticker);
            byte* free_slot = get_next_slot();

            cout << format("Free slot: {}\n", static_cast<void*>(free_slot));

            if ( (free_slot == nullptr)  || (free_slot + allocate_object_size > arena.get() + capacity )) {
                return unexpected(errc::not_enough_memory);
            }

            memcpy(free_slot, &parsed_ticker, allocate_object_size);
            return reinterpret_cast<T*>(free_slot);
        };

        expected<void, errc> deallocate(T* const parsed_ticker) {
            byte* slot = reinterpret_cast<byte*>(parsed_ticker);
            cout << format("Parsed ticker address to be deallocated: {}\n", static_cast<void*>(slot));

            // Check if the parsed ticker is within the boundaries of arena.
            if (slot < arena.get() || slot + sizeof(T) > arena.get() + capacity ) {
                return unexpected(errc::bad_address);
            }

            // Check if the parsed ticker start at the aligned boundary.
            if ((slot - arena.get()) % sizeof(T) != 0) {
                return unexpected(errc::invalid_argument);
            }
            cout << format("Next free slot: {}\n", static_cast<void*>(free_head));

            memcpy(slot, &free_head, sizeof(byte*));
            free_head = slot;
            return {};
        }

        // Returns every slot to the pool by rebuilding the free list from scratch:
        // each slot stores the address of the next slot, the last one stores nullptr.
        // A plain "free_head = arena.get()" is not enough, because allocated slots have
        // their link overwritten by object data and freed slots are linked in free order.
        //
        // Warning: any pointer previously returned by allocate() becomes dangling after
        // this call. Its slot is back on the free list and will be handed out again.
        void reset() {
            free_head = arena.get();

            for (size_t i {0}; i < max_num_objects; ++i) {
                byte* current_slot = free_head + (i * sizeof(T));

                byte* next_slot {nullptr};
                if (current_slot + sizeof(T) < free_head + capacity) {
                    next_slot = current_slot + sizeof(T);
                }

                // Store the address of the next slot as value in the current slot.
                memcpy(current_slot, &next_slot, sizeof(byte*));

                void* stored_ptr {nullptr};
                memcpy(&stored_ptr, current_slot, sizeof(stored_ptr));
                cout << format("idx: {}, own address: {}, address stored: {}\n", i, static_cast<void*>(current_slot), stored_ptr);
            }
        };
};


array<ParsedOptionTicker*, kNumTickers> add_tickers(const array<string, kNumTickers>& raw_tickers, Arena<ParsedOptionTicker>& arena) {
    array<ParsedOptionTicker*, kNumTickers> slots {};

    for (auto [idx, raw_ticker]: std::views::enumerate(raw_tickers)) {
        ParsedOptionTicker parsed_ticker {raw_ticker};
        expected<ParsedOptionTicker*, errc> res = arena.allocate(parsed_ticker);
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
    Arena<ParsedOptionTicker> arena {kNumTickers};

    array<string, kNumTickers> raw_tickers {"NASDAQ:AAPL:20261111:CALL:252500", "CBOE:AAPL:20261226:PUT:456300", "NYSE:GGL:20261226:PUT:989876"};

    // Allocate all tickers
    array<ParsedOptionTicker*, kNumTickers> slots = add_tickers(raw_tickers, arena);

    // Deallocate all tickers
    for (auto slot: slots) {
        auto dealloc_res = arena.deallocate(slot);
        if (!dealloc_res) {
            cout << format("Failed to deallocate ticker: {}\n", make_error_code(dealloc_res.error()).message());
            continue;
        }
    }

    // Allocate all tickers again
    array<ParsedOptionTicker*, kNumTickers> _ = add_tickers(raw_tickers, arena);

    cout << "Resetting the pool ..." << endl;
    arena.reset();

    return 0;
}


// ToDo:
// 1. No way for the caller to know if ParsedOptionTicker construction failed. Fix it.
