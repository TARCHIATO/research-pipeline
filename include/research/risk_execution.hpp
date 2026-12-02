#pragma once
#include "research/cost_policy.hpp"
#include "research/risk_estimator.hpp"
namespace research::risk_execution {
inline constexpr std::size_t order_capacity = 256, fill_capacity = 1024;
inline constexpr std::uint32_t operational_constraint = 512U;
struct Config final {
    risk_budget::Budget budget{};
    CostPolicyConfig policy{}; // only the full concave C01 objective
    std::uint64_t closure_source{29};
};
struct View final {
    Status status{Status::invalid};
    risk_budget::Assessment risk{};
    Quantity lower{}, upper{}, child{}, operational{};
    std::uint32_t breached{};
};
struct Admission final {
    Status status{Status::invalid};
    View before{}, after{};
    bool reducing{}, frozen_reference{};
};
enum class Reason : std::uint8_t {
    invalid,
    hold,
    trade,
    waiting,
    permission,
    quota,
    reduction,
    grid_residual,
    unavailable
};
struct Plan final {
    Status status{Status::invalid};
    Reason reason{Reason::invalid};
    View view{};
    CostDecision base{};
    Quantity lower{}, upper{}, target{}, suggested{};
    double objective{};
    bool cancel_buys{}, cancel_sells{}, fallback{};
};
[[nodiscard]] Status validate(const Config&) noexcept;
[[nodiscard]] View inspect(const Config&, const Account&, const Observation&,
                           const risk_budget::Inputs&, Time) noexcept;
[[nodiscard]] Admission admit(const Config&, const Account&, const Observation&,
                              const risk_budget::Inputs&, Time, const Permission&, Side, Quantity,
                              Quantity capacity_used = {}) noexcept;
[[nodiscard]] Plan choose(const Config&, const Account&, const Forecast&, const Observation&,
                          const risk_budget::Inputs&, Time, const Permission&,
                          Quantity capacity_used = {}) noexcept;
[[nodiscard]] Plan track(const Config&, const Account&, Quantity published_target,
                         const Observation&, const risk_budget::Inputs&, Time, const Permission&,
                         Quantity capacity_used = {}) noexcept;
[[nodiscard]] Result<Account> without_reservation(const Account&, const OrderRecord&) noexcept;
// Single-threaded bounded research execution composition, not RecordedRuntime/outbox.
// All financial facts enter the existing Ledger; no parallel PnL is maintained.
class Session final {
    struct Delivery {
        std::uint64_t context{};
        Quantity charge{};
        Time terminal_at{}, cancel_effective{}, deadline{};
        bool transmitted{}, terminal{}, cancel_ack{};
    };
    Config config_{};
    Ledger<order_capacity, fill_capacity> ledger_;
    FixedTable<Delivery, order_capacity> deliveries_{};
    Observation observation_{};
    Forecast forecast_{};
    risk_budget::Inputs inputs_{};
    Permission permission_{};
    Plan plan_{};
    Time now_{};
    std::uint64_t context_{}, next_order_{};
    Status fault_{Status::ok};
    bool known_{};
    [[nodiscard]] Status advance_clock(Time) noexcept;
    void refresh(Time) noexcept;
    void cancel_selected() noexcept;
    void terminal(std::uint64_t, Time) noexcept;

  public:
    explicit Session(Config c, Money cash) noexcept
        : config_(c), ledger_(c.budget.identity, cash) {}
    [[nodiscard]] const Account& account() const noexcept {
        return ledger_.account();
    }
    [[nodiscard]] const OrderRecord* order(std::uint64_t id) const noexcept {
        return ledger_.order(id);
    }
    [[nodiscard]] const Plan& plan() const noexcept {
        return plan_;
    }
    [[nodiscard]] Result<Time> transmission_deadline(std::uint64_t id) const noexcept {
        const auto* d = deliveries_.find(id);
        return d ? Result<Time>{d->deadline, Status::ok} : Result<Time>{{}, Status::unknown_order};
    }
    [[nodiscard]] Status fault() const noexcept {
        return fault_;
    }
    [[nodiscard]] Quantity capacity_used(Time, std::uint64_t exclude = 0) const noexcept;
    [[nodiscard]] Status update(const Observation&, const Forecast&, const risk_budget::Inputs&,
                                const Permission&, Time) noexcept;
    [[nodiscard]] Status tick(Time) noexcept;
    [[nodiscard]] Result<OrderRequest> reserve(Quantity signed_delta, Time) noexcept;
    [[nodiscard]] Status transmit(std::uint64_t, Time) noexcept;
    [[nodiscard]] Status accept(std::uint64_t, Time) noexcept;
    [[nodiscard]] Status reject(std::uint64_t, Time) noexcept;
    [[nodiscard]] Status request_cancel(std::uint64_t, Time) noexcept;
    // Confirmation records the exchange cutoff, retains the ledger reservation.
    [[nodiscard]] Status cancel_ack(std::uint64_t, Time exchange, Time now) noexcept;
    [[nodiscard]] Status fill(const Fill&) noexcept;
    [[nodiscard]] Status close(const OrderClosure&) noexcept;
};
} // namespace research::risk_execution
