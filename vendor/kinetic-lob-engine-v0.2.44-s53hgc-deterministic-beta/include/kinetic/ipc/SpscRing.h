#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace kinetic::ipc {

template <typename T, std::size_t Capacity>
class BoundedSpscRing final {
    static_assert(Capacity > 1U);
    static_assert((Capacity & (Capacity - 1U)) == 0U,
                  "SPSC capacity must be a power of two");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
                  "shared-memory positions must be lock-free");

    struct Slot final { T payload{}; };

public:
    BoundedSpscRing() = default;
    BoundedSpscRing(const BoundedSpscRing&) = delete;
    BoundedSpscRing& operator=(const BoundedSpscRing&) = delete;

    [[nodiscard]] bool tryPush(const T& record) noexcept {
        const std::uint64_t write = write_pos_.load(std::memory_order_relaxed);
        const std::uint64_t read = read_pos_.load(std::memory_order_acquire);
        if ((write - read) >= Capacity) {
            return false;
        }

        slots_[static_cast<std::size_t>(write) & (Capacity - 1U)].payload =
            record;
        write_pos_.store(write + 1U, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool tryPop(T& record) noexcept {
        const std::uint64_t read = read_pos_.load(std::memory_order_relaxed);
        const std::uint64_t write = write_pos_.load(std::memory_order_acquire);
        if (read == write) {
            return false;
        }

        record = slots_[static_cast<std::size_t>(read) & (Capacity - 1U)].payload;
        read_pos_.store(read + 1U, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::uint64_t writePosition() const noexcept {
        return write_pos_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t readPosition() const noexcept {
        return read_pos_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t size() const noexcept {
        return writePosition() - readPosition();
    }

    // Valid only while producer and consumer are stopped.
    void resetQuiescent() noexcept {
        read_pos_.store(0U, std::memory_order_relaxed);
        write_pos_.store(0U, std::memory_order_relaxed);
    }

private:
    alignas(64) std::atomic<std::uint64_t> write_pos_{0U};
    alignas(64) std::atomic<std::uint64_t> read_pos_{0U};
    std::array<Slot, Capacity> slots_{};
};

static_assert(std::is_standard_layout_v<BoundedSpscRing<std::uint64_t, 8U>>);

}  // namespace kinetic::ipc
