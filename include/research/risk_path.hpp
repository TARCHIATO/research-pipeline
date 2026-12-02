#pragma once
#include "research/risk_shock.hpp"
namespace research::risk_path {
inline constexpr std::size_t node_capacity = 256;
struct Node final {
    Time at{};
    Observation quote{};
    risk_budget::Inputs inputs{}; // available to the policy
    Quantity venue_volume{};      // synthetic venue only; not a sizing feature
};
struct Config final {
    risk_shock::Calibration calibration{};
    risk_shock::Policy policy{};
    int sign{1};
    Time end{};
    std::uint32_t max_orders{4095};
};
struct Wide final {
    std::uint64_t lo{}, hi{};
    constexpr bool operator==(const Wide&) const noexcept = default;
};
enum class Kind : std::uint8_t { node, submit, fill, end, clock };
struct Row final {
    Kind kind{};
    Time at{};
    std::uint64_t order{};
    Quantity position{}, pending_buy{}, pending_sell{}, requested{}, target{}, quota{},
        venue_capacity{};
    Money cash{}, fees{}, equity{}, execution_cost{}, price_pnl{};
    Price mid{};
    Status model_status{Status::unavailable}, gate_status{Status::unavailable};
    std::uint32_t breached{};
    std::uint64_t pacing_lo{}, pacing_hi{};
};
struct Summary final {
    Status status{Status::invalid};
    std::uint32_t orders{}, fills{}, rows{};
    bool trace_truncated{}, flat_completed{};
    Time asof{}, end{}, flatten_from{}, flat_at{};
    Duration breach_time{}, scenario_breach_time{}, unavailable_time{};
    Wide exposure_area{}, risk_area{}, excess_area{}, scenario_excess_area{};
    Quantity position{}, pending_buy{}, pending_sell{}, turnover{};
    Money cash{}, fees{}, initial_equity{}, final_equity{}, price_pnl{}, execution_cost{},
        maximum_drawdown{};
};
struct Workspace final {
    Ledger<> ledger{{}, {}};
    std::array<liquidation_schedule::Release, liquidation_schedule::heap_capacity> releases{};
    std::size_t release_count{};
    FixedTable<std::uint8_t, 8192> seen{};
};
// Bounded standalone research execution, not the native SessionEngine/outbox.
// Every submitted child and modeled venue fill enters the existing Ledger.
// Signal direction is fixed; the final node forces target zero until censoring.
[[nodiscard]] Summary run(const Config&, const liquidation_schedule::Input&, const Ledger<>&,
                          std::span<const Node>, Workspace&, std::span<Row> trace = {}) noexcept;
} // namespace research::risk_path
