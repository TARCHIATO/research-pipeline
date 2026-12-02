#pragma once

#include "kinetic_hjb/types.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace kinetic_hjb {

enum class UpdateCounterPolicy : std::uint8_t {
    disabled,
    enabled,
};

struct UpdateCountersSnapshot final {
    std::uint64_t published{};
    std::uint64_t invalid_state{};
    std::uint64_t stale_timestamp{};
    std::uint64_t clock_required{};
    std::uint64_t future_timestamp{};
    std::uint64_t expired_state{};
    std::uint64_t unstable_integration{};

    [[nodiscard]] constexpr std::uint64_t total() const noexcept {
        return published + invalid_state + stale_timestamp + clock_required + future_timestamp +
               expired_state + unstable_integration;
    }

    [[nodiscard]] constexpr std::uint64_t rejected() const noexcept {
        return invalid_state + stale_timestamp + clock_required + future_timestamp + expired_state +
               unstable_integration;
    }
};

static_assert(std::is_standard_layout_v<UpdateCountersSnapshot>);
static_assert(std::is_trivially_copyable_v<UpdateCountersSnapshot>);

namespace detail {

inline constexpr std::size_t update_result_count = 7;

[[nodiscard]] constexpr std::size_t update_result_index(UpdateResult result) noexcept {
    return static_cast<std::size_t>(result);
}

class DisabledUpdateCounters final {
  public:
    void record(UpdateResult) noexcept {}

    [[nodiscard]] constexpr UpdateCountersSnapshot snapshot() const noexcept { return {}; }
};

class alignas(cache_line_size) AtomicUpdateCounters final {
  public:
    void record(UpdateResult result) noexcept {
        counters_[update_result_index(result)].fetch_add(1, std::memory_order_relaxed);
    }

    [[nodiscard]] UpdateCountersSnapshot snapshot() const noexcept {
        return UpdateCountersSnapshot{
            .published = load(UpdateResult::published),
            .invalid_state = load(UpdateResult::invalid_state),
            .stale_timestamp = load(UpdateResult::stale_timestamp),
            .clock_required = load(UpdateResult::clock_required),
            .future_timestamp = load(UpdateResult::future_timestamp),
            .expired_state = load(UpdateResult::expired_state),
            .unstable_integration = load(UpdateResult::unstable_integration),
        };
    }

  private:
    [[nodiscard]] std::uint64_t load(UpdateResult result) const noexcept {
        return counters_[update_result_index(result)].load(std::memory_order_relaxed);
    }

    std::array<std::atomic<std::uint64_t>, update_result_count> counters_{};
    [[maybe_unused]] std::uint64_t reserved_{};
};

static_assert(alignof(AtomicUpdateCounters) == cache_line_size);
static_assert(sizeof(AtomicUpdateCounters) == cache_line_size);

} // namespace detail
} // namespace kinetic_hjb
