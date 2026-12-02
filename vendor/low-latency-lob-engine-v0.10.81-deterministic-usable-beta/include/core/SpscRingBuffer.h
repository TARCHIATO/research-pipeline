#ifndef CORE_SPSC_RING_BUFFER_H
#define CORE_SPSC_RING_BUFFER_H

#include <atomic>
#include <array>
#include <cstddef>
#include <type_traits>

// Lock-free single-producer/single-consumer ring buffer.
// Provides bounded, allocation-free communication between latency-sensitive
// execution paths and asynchronous processing threads.
template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    static_assert((Capacity & (Capacity - 1)) == 0 && Capacity > 0,
        "Capacity must be a power of two (branch-free masking).");
    static_assert(std::is_trivially_copyable<T>::value,
        "SpscRingBuffer is designed for POD wire-format events copied by value; T must be trivially copyable.");

public:
    // Enqueue from the producer side. Returns false when capacity is exhausted.
    bool try_push(const T& item) noexcept {
        std::size_t head = head_.load(std::memory_order_relaxed);
        std::size_t next_head = (head + 1) & MASK;

        // Synchronize with consumer progress before reusing freed slots.
        if (next_head == tail_.load(std::memory_order_acquire)) [[unlikely]] {
            return false;
        }

        buffer_[head] = item;
        head_.store(next_head, std::memory_order_release);
        return true;
    }

    // Dequeue from the consumer side. Returns false when no item is available.
    bool try_pop(T& out) noexcept {
        std::size_t tail = tail_.load(std::memory_order_relaxed);

        if (tail == head_.load(std::memory_order_acquire)) [[unlikely]] {
            return false;
        }

        out = buffer_[tail];
        tail_.store((tail + 1) & MASK, std::memory_order_release);
        return true;
    }

    // Approximate occupancy for telemetry; not suitable for synchronization.
    std::size_t size_approx() const noexcept {
        std::size_t h = head_.load(std::memory_order_acquire);
        std::size_t t = tail_.load(std::memory_order_acquire);
        return (h - t) & MASK;
    }

    static constexpr std::size_t capacity() { return Capacity; }

private:
    static constexpr std::size_t MASK = Capacity - 1;

    std::array<T, Capacity> buffer_{};

    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
};

#endif