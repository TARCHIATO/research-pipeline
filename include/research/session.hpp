#pragma once
#include "research/capital.hpp"
#include "research/events.hpp"
#include "research/liquidation_schedule.hpp"
#include "research/parent_cost.hpp"
#include "research/risk_publications.hpp"
#include "research/risk_state.hpp"
#include "research/target_policy.hpp"
namespace research {
enum class CancelState : std::uint8_t { requested, accepted, rejected, closed_by_source };
struct CancelAttempt final {
    std::uint64_t id{}, order_id{};
    Time requested{}, exchange{};
    CancelState state{CancelState::requested};
    bool transmitted{};
};
struct OrderDelivery final {
    std::uint64_t active_cancel{};
    bool transmitted{}, venue_confirmed{};
    Quantity risk_charge{};
    Time risk_deadline{}, risk_terminal_at{}, risk_cancel_effective{};
    bool risk_terminal{}, risk_cancel_ack{};
};
struct EventOutcome final {
    Status status{Status::ok};
    Status action_status{Status::ok}; // automatic cancellations/valuation; never
                                      // hides fill booking
    bool consumed{};
    std::uint64_t sequence{}, digest{}, cancel_id{};
    std::size_t generated_cancels{}, unresolved_cancels{}, unconfirmed_orders{};
    Account account{};
    Permission permission{};
    Decision decision{};
    TargetPublication target_policy{};
    ParentCostState parent_cost{};
    CostDecision cost_policy{};    // candidate snapshot at creation, before safety overrides
    CommitmentAction commitment{}; // recomputed from the current ledger
    Status cost_status{Status::unsupported};
    std::uint64_t cost_source{}, cost_version{};
    Time cost_observed_through{};
    std::array<std::uint8_t, 32> cost_provenance{};
    Quantity suggested_delta{};
    Money equity{};
    bool equity_fresh{};
    CapitalState capital{};
    bool reconciliation_required{};
    SafetyState safety{};
    NativeControl native{};
    Quantity native_remaining{};
    ParentView parent{};
    EpochView epoch{};
    PublishedForecast forecast{};
    Status forecast_status{Status::unavailable};
    Identity market_identity{};
    Status risk_status{Status::unsupported};
    std::uint64_t risk_version{};
    Quantity risk_capacity_used{};
    Time risk_valid_until{};
    std::array<std::uint8_t, 32> risk_provenance{};
    risk_execution::Plan risk_plan{};
    risk_liquidation::PaceView risk_pacing{};
    risk_liquidation::Forecast liquidation{};
};
class SessionEngine final {
    PipelineConfig config_{}; // immutable initial configuration, used by journal headers
    CostRuntimeConfig cost_runtime_{};
    FixedTable<CostUpdate, 1024> cost_updates_{};
    Time cost_observed_through_{};
    std::uint64_t cost_update_sequence_{};
    std::array<std::uint8_t, 32> cost_provenance_{};
    risk_publications::History risk_updates_{};
    risk_budget::Inputs risk_inputs_{};
    std::uint64_t risk_version_{};
    std::array<std::uint8_t, 32> risk_provenance_{};
    bool risk_available_{}, decision_forecast_known_{};
    Forecast decision_forecast_{};
    risk_liquidation::Pacer risk_pacer_{};
    Ledger<> ledger_;
    Supervisor supervisor_;
    FixedTable<OrderDelivery, 4096> delivery_{};
    FixedTable<CancelAttempt, 8192> cancels_{};
    FixedTable<AccountReconciliation, 4096> reconciliations_{};
    FixedTable<BorrowUpdate, 4096> borrow_updates_{};
    ParentBook parents_{};
    FixedTable<EpochView, 256> epochs_{};
    Identity market_identity_{};
    std::uint64_t epoch_id_{}, last_reconciliation_event_{}, last_account_fact_{};
    CapitalState capital_{};
    CapitalConfig capital_config_{};
    NativeControl native_{};
    Quantity native_remaining_{};
    std::uint64_t native_counter_{};
    Time native_grant_time_{};
    bool native_granted_{};
    std::uint64_t borrow_revision_{}, recovery_fence_sequence_{}, market_event_sequence_{};
    Time reconciled_through_{};
    DrawdownBudget drawdown_{};
    Observation market_{};
    Decision decision_{};
    TargetPublication target_policy_{};
    CostDecision cost_policy_{};
    ParentCostState parent_cost_{};
    PublishedForecast published_{};
    Status forecast_status_{Status::unavailable};
    std::uint64_t forecast_market_event_{};
    EncodedEvent last_wire_{};
    EventOutcome last_outcome_{};
    Time now_{};
    std::uint64_t sequence_{}, decision_counter_{}, cancel_counter_{},
        digest_{UINT64_C(14695981039346656037)};
    std::size_t unresolved_cancels_{}, unconfirmed_orders_{};
    bool market_known_{}, valid_config_{};
    Status risk_fault_{Status::ok};
    [[nodiscard]] risk_execution::Config risk_configuration() const noexcept;
    [[nodiscard]] Status risk_status_at(Time) const noexcept;
    [[nodiscard]] Time risk_until() const noexcept;
    [[nodiscard]] Quantity risk_capacity(Time, std::uint64_t exclude = 0) const noexcept;
    [[nodiscard]] Status receive_risk_update(const Event&, EventOutcome&) noexcept;
    [[nodiscard]] Result<Quantity> risk_suggestion(const Permission&, Time) const noexcept;
    [[nodiscard]] Status risk_order_status(std::uint64_t, Time, Quantity,
                                           bool keeping = false) const noexcept;
    void risk_pace_sync() noexcept;
    [[nodiscard]] Result<Quantity> risk_paced(Quantity, Time) const noexcept;
    void risk_after_fact(const Event&, Status) noexcept;
    void risk_cancel_orders(EventOutcome&) noexcept;
    void risk_export(EventOutcome&) const noexcept;
    void risk_hash(const EventOutcome&) noexcept;
    [[nodiscard]] Permission permission() noexcept;
    [[nodiscard]] Permission permission_at(Time) const noexcept;
    [[nodiscard]] bool hold_reductions_at(Time) const noexcept;
    [[nodiscard]] Result<Quantity> suggestion(const Permission&) noexcept;
    void refresh_capital() noexcept;
    void refresh_parent_cost() noexcept;
    [[nodiscard]] Status request_cancel(std::uint64_t, EventOutcome&) noexcept;
    void cancel_working(EventOutcome&, bool increasing_only = false,
                        bool current_decision = false) noexcept;
    void confirm_order(std::uint64_t) noexcept;
    void sync_parent_child(std::uint64_t, EventOutcome&, std::int64_t timed_delta = 0,
                           Time exchange = {}) noexcept;
    [[nodiscard]] Status choose_parent_decision() noexcept;
    [[nodiscard]] Status choose_forecast_decision(const Forecast&) noexcept;
    [[nodiscard]] Status receive_forecast(const Event&) noexcept;
    [[nodiscard]] Status receive_cost_update(const Event&, EventOutcome&) noexcept;
    [[nodiscard]] Result<Account> risk_account() const noexcept {
        return config_.tracking.mode == Mode::parent_execution
                   ? parents_.exposure(ledger_.account())
                   : Result<Account>{ledger_.account(), Status::ok};
    }
    [[nodiscard]] Duration decision_ttl() const noexcept {
        if (cost_runtime_.enabled && config_.tracking.mode == Mode::directional &&
            decision_.id != 0)
            return {target_policy_.valid_until.value >= decision_.created.value
                        ? target_policy_.valid_until.value - decision_.created.value
                        : 0};
        if (config_.published_forecast.enabled)
            return {published_.valid_until.value >= decision_.created.value
                        ? published_.valid_until.value - decision_.created.value
                        : 0};
        auto ttl = config_.tracking.mode == Mode::parent_execution ? config_.parent.decision_ttl
                                                                   : config_.forecast.ttl;
        if (cost_runtime_.enabled && decision_.id != 0)
            ttl.value =
                std::min(ttl.value, cost_runtime_.valid_until.value >= decision_.created.value
                                        ? cost_runtime_.valid_until.value - decision_.created.value
                                        : 0);
        return ttl;
    }
    [[nodiscard]] Status process(const Event&, EventOutcome&) noexcept;
    void hash(std::uint64_t) noexcept;

  public:
    explicit SessionEngine(PipelineConfig) noexcept;
    [[nodiscard]] Status envelope_status(const Event&) const noexcept;
    [[nodiscard]] EventOutcome apply(const Event&) noexcept;
    [[nodiscard]] const Account& account() const noexcept {
        return ledger_.account();
    }
    [[nodiscard]] Status risk_fault() const noexcept {
        return risk_fault_;
    }
    [[nodiscard]] risk_publications::View risk_publications() const noexcept {
        auto state = risk_updates_.view(config_.risk_control.history);
        if (!config_.risk_control.enabled)
            state.status = Status::unsupported;
        return state;
    }
    // Acceptance precedes derived forecast/risk/control decisions.
    [[nodiscard]] std::uint64_t observation_event_sequence() const noexcept {
        return market_event_sequence_;
    }
    [[nodiscard]] const Observation* observation() const noexcept {
        return market_known_ ? &market_ : nullptr;
    }
    [[nodiscard]] Identity market_identity() const noexcept {
        return market_identity_;
    }
    [[nodiscard]] EpochView epoch() const noexcept {
        const auto* r = epochs_.find(epoch_id_);
        return r ? *r : EpochView{};
    }
    [[nodiscard]] EpochView epoch(std::uint64_t id) const noexcept {
        const auto* r = epochs_.find(id);
        return r ? *r : EpochView{};
    }
    [[nodiscard]] bool epoch_pending() const noexcept {
        return epoch().phase == EpochPhase::pending;
    }
    [[nodiscard]] ParentView parent() const noexcept {
        return parents_.active();
    }
    [[nodiscard]] ParentView parent(std::uint64_t id) const noexcept {
        return parents_.get(id);
    }
    [[nodiscard]] const CapitalState& capital() const noexcept {
        return capital_;
    }
    [[nodiscard]] std::uint64_t borrow_revision() const noexcept {
        return borrow_revision_;
    }
    [[nodiscard]] const OrderRecord* order(std::uint64_t id) const noexcept {
        return ledger_.order(id);
    }
    [[nodiscard]] const OrderDelivery* delivery(std::uint64_t id) const noexcept {
        return delivery_.find(id);
    }
    [[nodiscard]] Status transmission_status(std::uint64_t order, Time now) const noexcept;
    [[nodiscard]] Result<Time> transmission_deadline(std::uint64_t order) const noexcept;
    [[nodiscard]] const CancelAttempt* cancel(std::uint64_t id) const noexcept {
        return cancels_.find(id);
    }
    [[nodiscard]] SafetyState safety(Time) const noexcept;
    [[nodiscard]] Time now() const noexcept {
        return now_;
    }
    // First representable instant at which an inclusive validity test changes.
    [[nodiscard]] Result<Time> next_wakeup() const noexcept;
    [[nodiscard]] std::uint64_t sequence() const noexcept {
        return sequence_;
    }
    [[nodiscard]] std::uint64_t digest() const noexcept {
        return digest_;
    }
    [[nodiscard]] const PipelineConfig& config() const noexcept {
        return config_;
    }
    [[nodiscard]] const CostRuntimeConfig& cost_runtime() const noexcept {
        return cost_runtime_;
    }
    [[nodiscard]] bool valid_config() const noexcept {
        return valid_config_;
    }
    [[nodiscard]] std::uint64_t native_counter() const noexcept {
        return native_counter_;
    }
    [[nodiscard]] bool native_granted() const noexcept {
        return native_granted_;
    }
    [[nodiscard]] Time native_grant_time() const noexcept {
        return native_grant_time_;
    }
    [[nodiscard]] liquidation_schedule::Projection
    project_liquidation(const liquidation_schedule::Assumptions&, liquidation_schedule::Workspace&,
                        std::span<liquidation_schedule::Step> trace = {}) const noexcept;
    [[nodiscard]] research::risk_state::State risk_state() const noexcept;
    // Read-only source of the last chosen directional decision; no recomputation.
    [[nodiscard]] const Forecast* decision_forecast() const noexcept {
        return decision_forecast_known_ ? &decision_forecast_ : nullptr;
    }
    [[nodiscard]] const EventOutcome& last_outcome() const noexcept {
        return last_outcome_;
    }
    template <class Function> void for_each_unconfirmed_order(Function&& f) const noexcept {
        delivery_.for_each([&](std::uint64_t id, const OrderDelivery& d) noexcept {
            if (!d.venue_confirmed)
                f(ledger_.order(id)->request, d.transmitted);
        });
    }
    template <class Function> void for_each_working_order(Function&& f) const noexcept {
        ledger_.for_each_order([&](std::uint64_t id, const OrderRecord& o) noexcept {
            if (o.state == OrderState::submitted || o.state == OrderState::accepted ||
                o.state == OrderState::reconciliation_required ||
                o.state == OrderState::cancel_pending)
                f(o, *delivery_.find(id));
        });
    }
    template <class Function> void for_each_pending_cancel(Function&& f) const noexcept {
        cancels_.for_each([&](std::uint64_t, const CancelAttempt& c) noexcept {
            if (c.state == CancelState::requested)
                f(c);
        });
    }
};
} // namespace research
