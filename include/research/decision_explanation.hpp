#pragma once
#include "research/native_actor.hpp"
namespace research::decision_explanation {
inline constexpr std::string_view contract = R"WHY70(RPDECISIONEXPLANATION070
scope L2_C01_05_B03_05_public_diagnostic exact_pre_intent_snapshot_before_postquote_risk_update no_policy_or_parameter_change
inputs actual_chosen_forecast_original_ambiguity resolved_entry_readjust_exit_borrow_costs actual_policy_grid_creation_position actual_permissions_native_quota_and_suggestion
objective q_mean_minus_ambiguity_absq_minus_half_gamma_variance_q2_minus_entry_readjust_exit_borrow fixed_bounded_grid_max129 no_hot_allocation
counterfactual remove_one_term_at_a_time_same_forecast_state_and_feasible_grid explanatory_only_never_sent_to_actor no_economic_performance_claim overlapping_causes_not_forced_exclusive
distinction raw_ambiguity_vs_exit_cost_folded_into_base_adjusted_ambiguity base_reason_vs_risk_layer_reason flat_first_lot_thresholds_include_half_curvature_step both_signs
validation finite_nonnegative_costs_and_penalties actual_candidate_and_objective_reconstructed tolerances_rel1e12_abs1e14 forecast_missing_not_zero_imputed current_account_may_differ_from_decision_creation_position safety_overrides_separate
)WHY70";
struct Terms final {
    double gain{}, ambiguity{}, risk{}, entry{}, readjustment{}, exit{}, borrow{}, objective{};
};
struct Explanation final {
    Status status{Status::unavailable};
    bool consistent{}, flat_thresholds{}, economic_hold{}, execution_blocked{}, costs_block{},
        risk_blocks{}, ambiguity_blocks{};
    bool already_reached{}, waiting_pending{};
    Quantity best{}, best_without_costs{}, best_without_risk{}, best_without_ambiguity{};
    Terms selected{};
    double hold{}, best_objective{}, without_costs_gain{}, without_risk_gain{},
        without_ambiguity_gain{}, long_threshold{}, short_threshold{}, plus_one{}, minus_one{};
};
[[nodiscard]] Terms decompose(Quantity q, Quantity current, const Forecast&, double gamma,
                              const ResolvedCosts&) noexcept;
[[nodiscard]] Explanation explain(const native_actor::IntentSnapshot&, double gamma) noexcept;
} // namespace research::decision_explanation
