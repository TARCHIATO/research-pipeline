#pragma once

#include "kinetic/pipeline/KineticPipeline.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace kinetic::replay {

template <std::size_t OrderCapacity>
struct StateVector final {
    std::array<shadow::OrderState, OrderCapacity> orders{};
    std::array<float, grid::kWidth> grid_mass{};
    std::array<float, grid::kWidth> rho{};
    features::FeatureSnapshot features{};
    std::size_t active_count{};
    std::uint64_t digest{1469598103934665603ULL};

    [[nodiscard]] bool operator==(const StateVector& other) const noexcept {
        if (active_count != other.active_count ||
            features.bid_depth != other.features.bid_depth ||
            features.ask_depth != other.features.ask_depth ||
            features.imbalance != other.features.imbalance ||
            features.ofi != other.features.ofi || features.valid != other.features.valid) {
            return false;
        }
        for (std::size_t index = 0U; index < active_count; ++index) {
            if (!(orders[index] == other.orders[index])) {
                return false;
            }
        }
        return grid_mass == other.grid_mass && rho == other.rho;
    }
};

namespace detail {

inline void mixState(std::uint64_t& digest, const std::uint64_t value) noexcept {
    std::uint64_t bits = value;
    for (std::size_t byte = 0U; byte < sizeof(value); ++byte) {
        digest ^= bits & 0xFFU;
        digest *= 1099511628211ULL;
        bits >>= 8U;
    }
}

inline void mixState(std::uint64_t& digest, const std::int32_t value) noexcept {
    mixState(digest, static_cast<std::uint64_t>(
                        static_cast<std::uint32_t>(value)));
}

inline void mixState(std::uint64_t& digest, const float value) noexcept {
    mixState(digest, static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(value)));
}

}  // namespace detail

template <std::size_t OrderCapacity>
[[nodiscard]] StateVector<OrderCapacity> makeStateVector(
    const pipeline::KineticPipeline<OrderCapacity>& pipeline) noexcept {
    StateVector<OrderCapacity> result{};
    if (!pipeline.shadow().copyActive(result.orders, result.active_count)) {
        result.active_count = 0U;
        return result;
    }

    // Canonical order independent of shadow slot allocation history.
    for (std::size_t index = 1U; index < result.active_count; ++index) {
        const shadow::OrderState key = result.orders[index];
        std::size_t cursor = index;
        while (cursor > 0U && key.order_id < result.orders[cursor - 1U].order_id) {
            result.orders[cursor] = result.orders[cursor - 1U];
            --cursor;
        }
        result.orders[cursor] = key;
    }

    for (std::size_t logical = 0U; logical < grid::kWidth; ++logical) {
        result.grid_mass[logical] = pipeline.grid().massAtLogical(logical);
    }
    result.rho = pipeline.density().rho;
    result.features = pipeline.features();

    detail::mixState(result.digest,
                     static_cast<std::uint64_t>(result.active_count));
    for (std::size_t index = 0U; index < result.active_count; ++index) {
        const shadow::OrderState& order = result.orders[index];
        detail::mixState(result.digest, order.order_id);
        detail::mixState(result.digest, order.price_ticks);
        detail::mixState(result.digest, order.quantity);
        detail::mixState(result.digest, static_cast<std::uint64_t>(order.side));
    }
    for (const float value : result.grid_mass) {
        detail::mixState(result.digest, value);
    }
    for (const float value : result.rho) {
        detail::mixState(result.digest, value);
    }
    detail::mixState(result.digest, result.features.bid_depth);
    detail::mixState(result.digest, result.features.ask_depth);
    detail::mixState(result.digest, result.features.imbalance);
    detail::mixState(result.digest, result.features.ofi);
    detail::mixState(result.digest,
                     result.features.valid ? std::uint64_t{1U}
                                            : std::uint64_t{0U});
    return result;
}

}  // namespace kinetic::replay
