#pragma once

#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <expected>
#include <new>
#include <system_error>
#include <iostream>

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
        std::expected<T*, std::errc> allocate(const T* value);
        std::expected<void, std::errc> deallocate(T* const ptr);
        void reset();
};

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
ObjectPool<T>::ObjectPool(size_t num_slots):
buffer_size_bytes {num_slots * sizeof(T)},
    num_slots {num_slots},
    buffer{static_cast<std::byte*>(::operator new[](buffer_size_bytes, kAlignment))}
{
    reset();
}

template<typename T>
std::byte* ObjectPool<T>::pop_free_slot() {
    std::byte* current_free_head = free_list_head;

    // Pop the head of the free list: the head slot stores the address of the
    // next free slot, which becomes the new head. Returns nullptr when the
    // pool is full.
    if (free_list_head != nullptr) {
        memcpy(&free_list_head, current_free_head, sizeof(std::byte*));
    }
    return current_free_head;
}

template<typename T>
std::expected<T*, std::errc> ObjectPool<T>::allocate(const T* value){
    std::byte* free_slot = pop_free_slot();

    // std::cout << std::format("Free slot: {}\n", static_cast<void*>(free_slot));

    if ( (free_slot == nullptr)  || (free_slot + sizeof(T) > buffer.get() + buffer_size_bytes )) {
        return std::unexpected(std::errc::not_enough_memory);
    }

    memcpy(free_slot, value, sizeof(T));
    return reinterpret_cast<T*>(free_slot);
};

template<typename T>
std::expected<void, std::errc> ObjectPool<T>::deallocate(T* const ptr) {
    std::byte* slot = reinterpret_cast<std::byte*>(ptr);
    // std::cout << std::format("Address to be deallocated: {}\n", static_cast<void*>(slot));

    // Reject pointers outside the pool's buffer.
    if (slot < buffer.get() || slot + sizeof(T) > buffer.get() + buffer_size_bytes ) {
        return std::unexpected(std::errc::bad_address);
    }

    // Reject pointers inside the buffer that don't start a slot.
    if ((slot - buffer.get()) % sizeof(T) != 0) {
        return std::unexpected(std::errc::invalid_argument);
    }
    // std::cout << std::format("Next free slot: {}\n", static_cast<void*>(free_list_head));

    memcpy(slot, &free_list_head, sizeof(std::byte*));
    free_list_head = slot;
    return {};
}

// Returns every slot to the pool by rebuilding the free list from scratch:
// each slot stores the address of the next slot, the last one stores nullptr.
// A plain "free_list_head = buffer.get()" is not enough, because allocated slots have
// their link overwritten by object data and freed slots are linked in free order.
//
// Warning: any pointer previously returned by allocate() becomes dangling after
// this call. Its slot is back on the free list and will be handed out again.
template<typename T>
void ObjectPool<T>::reset() {
    free_list_head = buffer.get();

    for (size_t i {0}; i < num_slots; ++i) {
        std::byte* current_slot = free_list_head + (i * sizeof(T));

        std::byte* next_slot {nullptr};
        if (current_slot + sizeof(T) < free_list_head + buffer_size_bytes) {
            next_slot = current_slot + sizeof(T);
        }

        // Store the address of the next slot as value in the current slot.
        memcpy(current_slot, &next_slot, sizeof(std::byte*));

        // void* stored_ptr {nullptr};
        // memcpy(&stored_ptr, current_slot, sizeof(stored_ptr));
        // std::cout << std::format("idx: {}, own address: {}, address stored: {}\n", i, static_cast<void*>(current_slot), stored_ptr);
    }
};
