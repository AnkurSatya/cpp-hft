#include "parsed_ticker.h"
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <expected>
#include <new>
#include <system_error>

using namespace std;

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

    public:
        Arena(size_t num_objects):
        capacity {num_objects * sizeof(T)},
            arena{static_cast<byte*>(::operator new[](capacity, align))}
        {
            free_head = arena.get();
        }

        expected<T*, errc> allocate(const T& parsed_ticker){
            byte* slot = free_head;
            size_t allocate_object_size = sizeof(parsed_ticker);
            if (slot + allocate_object_size > arena.get() + capacity ) {
                return unexpected(errc::not_enough_memory);
            }

            memcpy(free_head, &parsed_ticker, allocate_object_size);
            free_head += allocate_object_size;
            return reinterpret_cast<T*>(slot);
        };
        void deallocate(){};
};

int main() {
    size_t num_objects {10};
    Arena<ParsedOptionTicker> arena {num_objects};

    ParsedOptionTicker parsed_option_ticker {"NASDAQ:AAPL:20261111:CALL:252500"};
    expected<ParsedOptionTicker*, errc> res = arena.allocate(parsed_option_ticker);
    if (!res) {
        cout << make_error_code(res.error()).message() << endl;
        return 1;
    }
    res.value()->print();
    return 0;
}
