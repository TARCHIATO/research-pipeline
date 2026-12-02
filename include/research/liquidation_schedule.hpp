#pragma once
#include "research/risk_execution.hpp"
#include "research/risk_liquidation.hpp"
#include <span>
namespace research::liquidation_schedule {
inline constexpr std::size_t order_capacity = 4096, heap_capacity = 8192;
struct Assumptions final {
    bool resolve_live{}, extend_constant_model{};
    Duration resolution_latency{}, additional_fill_latency{}, minimum_interval{};
    std::uint32_t max_children{4096};
};
struct Charge final {
    std::uint64_t order{};
    Quantity quantity{};
    Time terminal_at{}, cancel_effective{};
    bool terminal{}, cancel_ack{};
};
struct Input final {
    Status status{Status::unavailable};
    Time now{}, valid_until{}, native_not_before{};
    bool native_time_overflow{}, pacing{}, reduction_permission{};
    std::uint64_t sequence{}, digest{}, closure_source{};
    Duration order_latency{}, native_interval{};
    risk_execution::Config risk{};
    CapitalConfig broker{};
    Observation observation{};
    risk_budget::Inputs inputs{};
    risk_liquidation::Pacer pacer{};
    std::span<const Charge> charges{};
};
enum class Reason : std::uint8_t {
    complete,
    input,
    unresolved_live,
    no_capacity,
    risk_or_capital,
    quota,
    time_overflow,
    expired_model,
    bounded_capacity,
    closure_authority
};
enum Wait : std::uint32_t { quota_wait = 1U, pacing_wait = 2U, cadence_wait = 4U };
struct Scenario final {
    Status status{Status::unavailable};
    Reason reason{Reason::input};
    Quantity inventory{}, remaining{}, reserved{};
    std::uint32_t children{};
    Time resolution{}, first_submit{}, last_submit{}, completion{};
    Duration idle{}, fill_time{};
    Money final_cash{}, final_fees{}, final_financing{};
    bool model_renewal_required{}, readmission_required{}, inventory_defined{};
};
struct Projection final {
    Status status{Status::unavailable};
    Reason reason{Reason::input};
    std::uint64_t sequence{}, digest{};
    Time asof{}, valid_until{};
    std::array<Scenario, 4> scenarios{}; // none, all buys, all sells, both
    std::uint32_t worst{}, completed{}, trace_rows{};
    bool trace_truncated{}, conditional{true}, reduction_permission{};
};
struct Step final {
    std::uint32_t scenario{}, index{}, waits{};
    Time submitted{}, filled{}, quota_release{};
    Quantity before{}, quantity{}, after{}, quota_before{}, quota_after{};
    std::uint64_t credit_lo{}, credit_hi{};
    Money cash{}, fees{};
};
struct Release final {
    Time at{};
    Quantity quantity{};
};
// Caller-owned scratch; allocate once outside the event loop. Not a second real account.
struct Workspace final {
    Ledger<> modeled{{}, {}};
    std::array<Charge, order_capacity> captured{};
    std::array<Release, heap_capacity> heap{};
    std::size_t heap_size{};
    FixedTable<std::uint8_t, 8192> seen{};
};
// Read-only conditional policy simulation, never an order authorization.
[[nodiscard]] Projection project(const Input&, const Ledger<>&, const Assumptions&, Workspace&,
                                 std::span<Step> trace = {}) noexcept;
} // namespace research::liquidation_schedule
