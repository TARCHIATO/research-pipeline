#pragma once
#include "research/target_policy.hpp"
#include <array>
namespace research {
inline constexpr std::uint32_t cost_policy_schema = 1;
// Explicit scenario costs, not estimates inferred from market observations.
/** Explicit monetary execution, readjustment and borrowing scenario; not an inferred venue tariff. */
struct CostModel final {
    double buy_entry_extra{}, sell_entry_extra{}, buy_exit_extra{}, sell_exit_extra{};
    double readjustment{}; // currency/asset changed, additional to execution cost
    double short_borrow_per_asset_second{};
    Money fee_per_asset{};
    constexpr bool operator==(const CostModel&) const noexcept = default;
};
// Initial scenario; live replacements require an explicit session capability.
struct CostRuntimeConfig final {
    bool enabled{};
    std::uint64_t source{}, version{};
    Time available{}, valid_until{};
    Duration horizon{};
    CostModel model{};
};
// Provenance is a declared artifact SHA-256, not authentication of a publisher.
struct CostUpdate final {
    std::uint64_t source{}, expected_version{}, version{};
    Identity identity{};
    Time observed_through{}, available{}, valid_until{};
    Duration horizon{};
    std::array<std::uint8_t, 32> provenance{};
    CostModel model{};
    constexpr bool operator==(const CostUpdate&) const noexcept = default;
};
[[nodiscard]] bool valid_cost_runtime(const CostRuntimeConfig&, Mode, Duration, Money) noexcept;
[[nodiscard]] Status cost_runtime_status(const CostRuntimeConfig&, Time) noexcept;
struct ResolvedCosts final {
    Status status{Status::invalid};
    Mode mandate{Mode::directional};
    Duration horizon{};
    double buy_entry{}, sell_entry{}, readjustment{}, long_exit{}, short_exit{}, short_borrow{};
};
struct CostProjection final {
    Status status{Status::invalid};
    double entry{}, readjustment{}, exit{}, borrow{}, total{};
};
[[nodiscard]] ResolvedCosts resolve_costs(const Observation&, Duration, double change_floor,
                                          const CostModel&, Mode) noexcept;
[[nodiscard]] CostProjection project_costs(Quantity current, Quantity terminal,
                                           const ResolvedCosts&) noexcept;
/** Score a terminal inventory in declared monetary units, including risk, ambiguity and projected execution costs. */
[[nodiscard]] double cost_objective(Quantity terminal, Quantity current, const Forecast&,
                                    double risk_aversion, const ResolvedCosts&) noexcept;
enum class CommitmentReason : std::uint8_t {
    none,
    at_target,
    already_covered,
    opposite_pending,
    excess_pending,
    permission,
    constrained,
    invalid,
    unsupported
};
struct CommitmentAction final {
    Status status{Status::invalid};
    CommitmentReason reason{CommitmentReason::invalid};
    Quantity desired{}, pending_same{}, pending_opposite{}, delta{};
    bool cancel_buys{}, cancel_sells{};
};
// Cancellation flags are requests, never permission to free a reservation.
[[nodiscard]] CommitmentAction commitment_action(Quantity target, const Account&, Quantity bound,
                                                 const Permission&, const TrackingConfig&,
                                                 Quantity step = {1}) noexcept;
enum class DecisionVariant : std::uint8_t { full, fixed_sign, without_costs, without_prudence };
struct DecisionPolicy final {
    DecisionVariant variant{DecisionVariant::full};
    Quantity fixed_sign_size{};
    std::uint8_t exposure_eighths{8};
    constexpr bool operator==(const DecisionPolicy&) const noexcept = default;
};
[[nodiscard]] bool valid_decision_policy(const DecisionPolicy&, Quantity step) noexcept;
[[nodiscard]] bool default_decision_policy(const DecisionPolicy&) noexcept;
struct CostPolicyConfig final {
    TargetConfig target{};
    RiskConfig risk{};
    TrackingConfig tracking{};
    Quantity step{1};
    CostModel costs{};
    DecisionPolicy selection{};
};
struct CostDecision final {
    Status status{Status::invalid};
    TargetPublication policy{};
    ResolvedCosts costs{};
    CostProjection projected{};
    CommitmentAction action{};
    double adjusted_mean{}, adjusted_ambiguity{}, average_change_cost{};
};
// Runtime building block. Persistent SessionEngine integration is separate;
// this API never fabricates a core decision ID or posts projected costs.
[[nodiscard]] CostDecision cost_decision(const Account&, const Forecast&, const Observation&,
                                         Time now, const Permission&,
                                         const CostPolicyConfig&) noexcept;
} // namespace research
