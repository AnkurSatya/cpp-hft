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

template<typename T>
class ObjectPool {
    private:
        const size_t buffer_size_bytes;
        const size_t num_slots;
        std::byte* free_list_head;
        static constexpr auto kAlignment = std::align_val_t{alignof(T)};
        struct AlignedDelete {
            // The leading :: calls the global aligned operator delete[], the one that
            // matches the global ::operator new[] used in the constructor, and not a
            // class-specific operator delete[] that some type might declare.
            void operator()(std::byte* p) const noexcept {
                ::operator delete[](p, kAlignment);
            }
        };
        std::unique_ptr<std::byte[], AlignedDelete> buffer;

        std::byte* pop_free_slot();

    public:
        ObjectPool(size_t num_slots);
        std::expected<T*, std::errc> allocate(const T& value);
        std::expected<void, std::errc> deallocate(T* const ptr);
        void reset();
};
