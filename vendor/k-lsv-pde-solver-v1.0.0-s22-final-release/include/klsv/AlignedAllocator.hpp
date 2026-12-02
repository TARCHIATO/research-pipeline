#pragma once

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>
#include <type_traits>
#include <vector>

#if defined(_MSC_VER)
#include <malloc.h>
#endif

namespace klsv {

namespace detail {
inline std::atomic<std::size_t> aligned_allocation_counter{0U};
} // namespace detail

/** Number of successful allocations made through AlignedAllocator. */
[[nodiscard]] inline std::size_t aligned_allocation_count() noexcept {
    return detail::aligned_allocation_counter.load(std::memory_order_relaxed);
}

/** STL-compatible allocator whose returned storage starts on Alignment bytes. */
template <class T, std::size_t Alignment = 64> class AlignedAllocator {
    static_assert(Alignment >= alignof(T));
    static_assert((Alignment & (Alignment - 1U)) == 0U, "Alignment must be a power of two");

  public:
    using value_type = T;                   ///< Allocated element type.
    using size_type = std::size_t;          ///< Unsigned allocation size type.
    using difference_type = std::ptrdiff_t; ///< Signed pointer difference type.
    using is_always_equal = std::true_type; ///< Allocator instances are interchangeable.
    using propagate_on_container_move_assignment = std::true_type; ///< Storage may be moved.

    /** Standard allocator rebinding hook. */
    template <class U> struct rebind {
        using other = AlignedAllocator<U, Alignment>; ///< Allocator rebound to U.
    };

    constexpr AlignedAllocator() noexcept = default;

    /** Converts from an allocator with the same alignment. */
    template <class U> constexpr AlignedAllocator(const AlignedAllocator<U, Alignment>&) noexcept {}

    /** Allocates count elements aligned to Alignment bytes. */
    [[nodiscard]] T* allocate(size_type count) {
        if (count > max_size()) {
            throw std::bad_array_new_length{};
        }
        if (count == 0U) {
            return nullptr;
        }

        const auto bytes = count * sizeof(T);
        const auto rounded = (bytes + Alignment - 1U) & ~(Alignment - 1U);
        void* storage = nullptr;
#if defined(_MSC_VER)
        storage = _aligned_malloc(rounded, Alignment);
#else
        storage = std::aligned_alloc(Alignment, rounded);
#endif
        if (storage == nullptr) {
            throw std::bad_alloc{};
        }
        detail::aligned_allocation_counter.fetch_add(1U, std::memory_order_relaxed);
        return static_cast<T*>(storage);
    }

    /** Releases storage returned by allocate(). */
    void deallocate(T* pointer, size_type) noexcept {
#if defined(_MSC_VER)
        _aligned_free(pointer);
#else
        std::free(pointer);
#endif
    }

    /** Returns the largest safely roundable allocation count. */
    [[nodiscard]] constexpr size_type max_size() const noexcept {
        return (std::numeric_limits<size_type>::max() - (Alignment - 1U)) / sizeof(T);
    }
};

template <class T, class U, std::size_t Alignment>
[[nodiscard]] constexpr bool operator==(const AlignedAllocator<T, Alignment>&,
                                        const AlignedAllocator<U, Alignment>&) noexcept {
    return true;
}

template <class T, class U, std::size_t Alignment>
[[nodiscard]] constexpr bool operator!=(const AlignedAllocator<T, Alignment>& lhs,
                                        const AlignedAllocator<U, Alignment>& rhs) noexcept {
    return !(lhs == rhs);
}

template <class T> using AlignedVector = std::vector<T, AlignedAllocator<T, 64>>;

} // namespace klsv
