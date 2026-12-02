#pragma once
#include "research/risk_consumer.hpp"
#include "research/source_journal.hpp"
namespace research {
struct ControlReservation final {
    Status status{Status::unavailable};
    risk_consumer::Reason reason{risk_consumer::Reason::unsupported};
    bool committed{}, reserved{};
    std::uint64_t source_sequence{}, account_sequence{};
    Time at{};
};
// Consumer-thread adapter. The guard checks external ingress notices; transport
// remains a separate operation through the existing fresh outbox protocol.
template <class Runtime> class BasicRiskConsumer final {
    Runtime& runtime_;

  public:
    explicit BasicRiskConsumer(Runtime& runtime) noexcept : runtime_(runtime) {}
    [[nodiscard]] risk_consumer::Frame frame(Time now) const noexcept {
        risk_consumer::Frame f{};
        const auto& core = runtime_.engine();
        f.risk = core.risk_state();
        f.diagnostics = runtime_.risk_producer_state();
        const auto admission = runtime_.admission(now);
        auto& c = f.context;
        c.stamp = {core.market_identity(),
                   runtime_.input_sequence(),
                   core.sequence(),
                   core.digest(),
                   f.risk.decision.id,
                   f.risk.publication_version,
                   f.risk.native.id,
                   runtime_.service().boot,
                   runtime_.service().calibration.revision,
                   runtime_.source_time(),
                   core.now()};
        c.now = now;
        c.permission = admission.intent;
        c.increase_until = admission.increase_until;
        c.reduce_until = admission.reduce_until;
        c.service_required = runtime_.config().service.required;
        c.service_until =
            c.service_required ? runtime_.service().calibration.valid_until : Time{UINT64_MAX};
        c.requires_boot = runtime_.requires_boot();
        c.poisoned = runtime_.poisoned();
        c.producer_enabled = runtime_.config().risk_producer.enabled;
        c.market_ready = runtime_.control_market_ready();
        return f;
    }
    [[nodiscard]] risk_consumer::Intent prepare(risk_consumer::Request request,
                                                Time now) const noexcept {
        auto intent = risk_consumer::prepare(frame(now), request);
        if (runtime_.engine().order(request.order_id)) {
            intent.status = Status::conflict;
            intent.reason = risk_consumer::Reason::duplicate_id;
            intent.quantity = {};
        }
        return intent;
    }
    template <class Guard>
    [[nodiscard]] ControlReservation reserve(const risk_consumer::Intent& intent, Time now,
                                             const ClockEnvelope& clock, Guard&& guard) {
        ControlReservation receipt{};
        receipt.at = now;
        const auto gate = guard();
        if (gate != Status::ok) {
            receipt.status = gate;
            receipt.reason = risk_consumer::Reason::guard;
            return receipt;
        }
        const auto checked = risk_consumer::validate(frame(now), intent);
        if (checked.status != Status::ok || checked.reason != risk_consumer::Reason::ready) {
            receipt.status = checked.status;
            receipt.reason = checked.reason;
            return receipt;
        }
        if (runtime_.engine().order(intent.request.order_id)) {
            receipt.status = Status::conflict;
            receipt.reason = risk_consumer::Reason::duplicate_id;
            return receipt;
        }
        if (runtime_.config().service.required) {
            const auto status = runtime_.intent_clock_status(clock, now);
            if (status != Status::ok) {
                receipt.status = status;
                receipt.reason = risk_consumer::Reason::clock;
                return receipt;
            }
        }
        SourceInput input{};
        input.kind =
            runtime_.config().service.required ? SourceKind::clocked_action : SourceKind::action;
        input.available = now;
        input.clock = clock;
        input.action.kind = EventKind::submit;
        input.action.order = {intent.request.order_id,
                              intent.stamp.decision,
                              intent.stamp.identity,
                              intent.side,
                              intent.quantity,
                              now,
                              0};
        const auto out = runtime_.append(input);
        receipt.committed = true;
        receipt.source_sequence = runtime_.input_sequence();
        receipt.account_sequence = runtime_.engine().sequence();
        const auto* order = runtime_.engine().order(intent.request.order_id);
        receipt.reserved = order && order->request == input.action.order;
        receipt.status = out.source_status != Status::ok ? out.source_status
                         : runtime_.engine().last_outcome().status != Status::ok
                             ? runtime_.engine().last_outcome().status
                             : runtime_.engine().last_outcome().action_status;
        if (!receipt.reserved && receipt.status == Status::ok)
            receipt.status = Status::unavailable;
        receipt.reason = receipt.reserved && receipt.status == Status::ok
                             ? risk_consumer::Reason::ready
                             : risk_consumer::Reason::account_rejected;
        return receipt;
    }
};
using RiskConsumer = BasicRiskConsumer<DurableRecordedRuntime>;
} // namespace research
