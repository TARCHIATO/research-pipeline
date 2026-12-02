#pragma once
#include "research/events.hpp"
#include "research/risk_liquidation.hpp"
namespace research::risk_state {
inline constexpr std::uint32_t schema = 1;
enum class CapitalConvention : std::uint8_t { pending_fill_corners_stressed_equity = 1 };
enum class RiskConvention : std::uint8_t { worst_pending_absolute_move_over_horizon = 1 };
enum class EquityConvention : std::uint8_t { ledger_bid_ask_without_additional_exit_fees = 1 };
enum Incident : std::uint32_t {
    unsupported = 1U,
    missing_market = 2U,
    missing_model = 4U,
    unusable_model = 8U,
    account_fault = 16U,
    unusable_cost = 32U,
    unusable_decision = 64U,
    capital_breach = 128U,
    drawdown_latch = 256U,
    constraint_breach = 512U,
    no_capacity = 1024U,
    retained_quota_full = 2048U,
    pacing_unusable = 4096U,
    pacing_empty = 8192U,
    native_unusable = 16384U,
    native_empty = 32768U,
    increase_blocked = 65536U,
    reduction_blocked = 131072U,
    pending_cancel = 262144U,
    unconfirmed_order = 524288U,
    last_event_issue = 1048576U,
    last_action_issue = 2097152U
};
struct Age final {
    Duration value{};
    bool defined{};
};
struct State final {
    std::uint32_t version{schema};
    CapitalConvention capital_convention{CapitalConvention::pending_fill_corners_stressed_equity};
    RiskConvention risk_convention{RiskConvention::worst_pending_absolute_move_over_horizon};
    EquityConvention equity_convention{
        EquityConvention::ledger_bid_ask_without_additional_exit_fees};
    Identity identity{};
    Time asof{};
    std::uint64_t sequence{}, digest{};
    // status describes C02/account availability; operational gates stay separate.
    Status status{Status::unsupported}, model_status{Status::unsupported}, fault{Status::ok},
        cost_status{Status::unsupported}, decision_status{Status::unavailable},
        equity_status{Status::unavailable};
    bool supported{}, market_known{}, model_available{}, accepted_model_present{}, pacing_enabled{},
        native_required{}, last_event_defined{}, equity_fresh{};
    Account account{};
    Observation market{};
    risk_budget::Budget declared{};
    risk_execution::Config effective{};
    CapitalConfig broker_config{};
    risk_budget::Inputs inputs{};
    std::uint64_t publisher{}, publication_version{}, borrow_revision{};
    std::array<std::uint8_t, 32> model_provenance{}, cost_provenance{};
    CostRuntimeConfig costs{};
    Time cost_observed_through{};
    Age quote_age{}, model_age{}, basis_age{};
    Time model_until{}, decision_until{};
    bool model_deadline_defined{}, decision_deadline_defined{};
    Decision decision{};
    Quantity effective_target{}, runtime_delta{}, quota_used{}, quota_remaining{},
        constraint_child{};
    risk_execution::View view{};
    risk_execution::Plan plan{};
    risk_liquidation::PaceView pacing{};
    risk_liquidation::Forecast liquidation{};
    CapitalState capital{};
    SafetyState safety{};
    DrawdownBudget drawdown{};
    Money equity{};
    NativeControl native{};
    Quantity native_remaining{};
    Time next_native_grant{};
    bool native_grant_overflow{};
    std::size_t unresolved_cancels{}, unconfirmed_orders{};
    Status last_event_status{Status::ok}, last_action_status{Status::ok};
    std::uint32_t incidents{};
};
struct Check final {
    Status status{Status::unavailable};
    bool constraint_only{true}; // no order/decision/native/service authorization
    risk_execution::Admission admission{};
    CapitalState broker_before{}, broker_after{};
};
// Current captured account, permissions, C02 limits, quota, pacing and broker.
// Does not authorize dispatch, consume votes/credit, or validate a future time.
[[nodiscard]] Check check_constraints(const State&, Side, Quantity) noexcept;
static_assert(std::is_trivially_copyable_v<State>);
} // namespace research::risk_state
