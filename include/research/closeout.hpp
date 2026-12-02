#pragma once
#include "research/contracts.hpp"
#include <string_view>
namespace research {
inline constexpr std::string_view closeout_contract = R"CLOSE(RPNATIVECLOSEOUT001
scope opt_in_scheduled_exit_public_conformance no_fit_no_selection_no_reserved_data no_financing_no_evaluator_no_crash_recovery
configuration immutable_begin_deadline_before_boot account_config19_outer_wrapper_of_legacy_or_native18 disabled_zero_schedule_preserves_old_bytes no_new_event_kind
context directional_C02_cost_runtime_native_control_required positive_begin_deadline_after_begin_by_more_than_latency bounded_INT64_time
selection only_after_valid_normal_forecast_and_C01_C02_candidate selected_target_zero reason_scheduled_closeout candidate_diagnostics_retained no_Alpha_or_quote_gate_bypass
permission at_begin_inclusive_increase_false reduction_only_if_existing_guards_allow at_deadline_exclusive_reduce_false no_later_reopen
handoff last_allowed_deadline_minus_latency_minus1 arrival_strictly_before_deadline no_last_tick_forward_fill
actor liquidation_segment_intents_only_when_opted_in current_inventory_and_native_quota_bound_no_cross_zero serialize_IOCs current_risk_sample_after_intent
venue actual_arrival_BBO top_stock_shared_flow_limit_fee_guards existing_accepted_fill_closure no_cancel_ack_or_fill_fabrication
residual blocked_by_liquidity_or_model_or_guard_remains_visible_and_censored no_forced_flatten no_guarantee_of_completion
fixture public_observable_depth_bias_long_short_and_liquidation_bid_stock_below_one_lot known_price_innovations no_strategy_profit_claim
activation requires_new_E01_05_design_including050_051_052_053_054_055_and_evaluator_before_experimental_data G2_open
)CLOSE";
struct CloseoutConfig final {
    bool enabled{};
    Time begin{}, deadline{};
    constexpr bool operator==(const CloseoutConfig&) const noexcept = default;
};
[[nodiscard]] inline bool valid_closeout(CloseoutConfig c, Duration latency) noexcept {
    if (!c.enabled)
        return c == CloseoutConfig{};
    return c.begin.value > 0 && c.deadline.value > c.begin.value &&
           c.deadline.value <= static_cast<std::uint64_t>(INT64_MAX) && latency.value > 0 &&
           c.deadline.value - c.begin.value > latency.value;
}
[[nodiscard]] inline bool closeout_active(CloseoutConfig c, Time now) noexcept {
    return c.enabled && now.value >= c.begin.value;
}
[[nodiscard]] inline Result<Time> closeout_handoff_deadline(CloseoutConfig c,
                                                            Duration latency) noexcept {
    return c.enabled && valid_closeout(c, latency)
               ? Result<Time>{{c.deadline.value - latency.value - 1}, Status::ok}
               : Result<Time>{{}, Status::unavailable};
}

} // namespace research
