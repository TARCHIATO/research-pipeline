#pragma once
#include "research/units.hpp"
#include <array>
#include <span>

namespace research::data {
inline constexpr std::uint32_t feature_schema = 1;
struct FeatureConfig final {
    Price tick{1};
    Duration ttl{1'000'000};
};
/** Causal book features retaining the observation provenance and availability clock. */
struct FeatureState final {
    std::uint32_t version{feature_schema};
    Observation quote{};
    Time computed{}, valid_until{};
    Price spread{};
    Ticks spread_ticks{};
    Quantity ofi_event{}, ofi_since_snapshot{};
    double imbalance{};
    bool imbalance_known{};
    Status status{Status::unavailable};
    constexpr bool operator==(const FeatureState&) const noexcept = default;
};
// A stock at the best prices, not the all-grid depth/flow of native M2.
/** Stateful BBO feature admission; resets and stale observations are part of the contract. */
class FeatureEngine final {
    FeatureConfig config_{};
    FeatureState state_{};
    bool ready_{};

  public:
    explicit FeatureEngine(FeatureConfig c = {}) noexcept : config_(c) {}
    [[nodiscard]] Result<FeatureState> observe(const Observation&, Time now) noexcept;
    [[nodiscard]] Result<FeatureState> current(Time now) const noexcept;
    void invalidate() noexcept {
        ready_ = false;
    }
};
struct BookLevel final {
    Side side{Side::buy};
    Price price{};
    Quantity size{};
};
// Slow independent top-of-book oracle: accepts unsorted, repeated price levels.
[[nodiscard]] Result<Observation> top_from_levels(std::span<const BookLevel>, Stamp) noexcept;
inline constexpr std::size_t feature_count = 4;
using FeatureVector = std::array<double, feature_count>;
// imbalance, spread in ticks, event OFI / current depth, log(depth / one asset).
[[nodiscard]] Result<FeatureVector> feature_vector(const FeatureState&) noexcept;
[[nodiscard]] bool valid_quote(const Observation&) noexcept;
} // namespace research::data
