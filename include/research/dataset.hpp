#pragma once
#include "research/features.hpp"
#include <limits>

namespace research::data {
inline constexpr std::uint32_t label_schema = 1;
inline constexpr std::size_t no_quote = std::numeric_limits<std::size_t>::max();
struct LabelConfig final {
    Duration latency{200'000}, horizon{500'000}, max_wait{200'000}, max_quote_gap{500'000};
    Price fee_per_side{100}; // price units per asset per leg; no quantity/fill assumption
};
struct LabelRequest final {
    std::uint64_t id{};
    FeatureState features{};
    Time decision{};
    std::size_t source_index{no_quote};
};
enum class LabelStatus : std::uint8_t {
    mature,
    invalid_features,
    pending_entry,
    entry_timeout,
    pending_exit,
    exit_timeout,
    discontinuity,
    overflow
};
struct QuoteMetadata final {
    std::uint64_t segment{};
};
struct LabelRow final {
    std::uint32_t version{label_schema};
    LabelRequest request{};
    LabelStatus status{LabelStatus::invalid_features};
    std::size_t basis_index{no_quote}, entry_index{no_quote}, exit_index{no_quote};
    Time entry_due{}, exit_due{}, mature_at{};
    std::int64_t mid_change_twice{}; // twice the mid movement in price units; exact half ticks
    Price long_net{}, short_net{};   // indicative aggressive round trips, not realized P&L
};
// Quotes are ordered by local availability; requests by decision and source
// index (ties permitted, IDs strictly increasing). Only the
// prefix available by cutoff is read. Caller-owned workspace/output: O(N+M),
// no allocations. A broken stream remains unusable until a full snapshot.
[[nodiscard]] Result<std::size_t> make_labels(std::span<const Observation>,
                                              std::span<const LabelRequest>, const LabelConfig&,
                                              Time cutoff, std::span<QuoteMetadata> workspace,
                                              std::span<LabelRow> output) noexcept;

enum class Fold : std::uint8_t { excluded, train, validation, test };
enum class Exclusion : std::uint8_t { none, immature, purged, embargo, outside };
struct Membership final {
    Fold fold{Fold::excluded};
    Exclusion reason{Exclusion::immature};
    constexpr bool operator==(const Membership&) const noexcept = default;
};
struct SplitConfig final {
    Time validation_begin{}, test_begin{}, test_end{};
    Duration embargo{};
};
[[nodiscard]] bool valid_split(const SplitConfig&) noexcept;
[[nodiscard]] Membership membership(const LabelRow&, const SplitConfig&) noexcept;
// Offline cooperative cancellation/resource checks; callbacks may throw.
struct Checkpoint final {
    void (*run)(void*){};
    void* context{};
    void operator()() const {
        if (run)
            run(context);
    }
};
struct Normalizer final {
    std::uint32_t version{1};
    FeatureVector mean{}, scale{};
    std::uint64_t count{};
    Time training_until{}, fitted_before{};
    Status status{Status::unavailable};
};
// Membership is recomputed from immutable split boundaries, never accepted
// from a caller-supplied "train" flag. Population standard deviation, scale=1
// for constant columns. All fitted observations must mature before validation.
[[nodiscard]] Result<Normalizer> fit_normalizer(std::span<const LabelRow>,
                                                const SplitConfig&) noexcept;
[[nodiscard]] Result<Normalizer> fit_normalizer(std::span<const LabelRow>, const SplitConfig&,
                                                Checkpoint);
[[nodiscard]] Result<FeatureVector> normalize(const FeatureState&, const Normalizer&) noexcept;
} // namespace research::data
