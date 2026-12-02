#pragma once
#include "research/source_journal.hpp"
namespace research {
struct TransportResult final {
    Handoff outcome{Handoff::uncertain};
    Time at{};
};
struct DispatchOutcome final {
    Status status{Status::unavailable};
    std::uint64_t attempt{};
    bool called{};
    Handoff outcome{Handoff::not_sent};
    Time checked{}, handoff{}, received{};
    bool late{};
};
// Consumer-only. The transport callback is a bounded local handoff, must honor
// IOC/limit/valid_until, and must not reenter the account. It creates no fills.
template <class Runtime> class BasicOutboxDispatcher final {
    Runtime& runtime_;
    [[nodiscard]] SourceInput record(DispatchStage stage, std::uint64_t id, Time now) const {
        SourceInput i{};
        i.kind = SourceKind::dispatch;
        i.available = now;
        i.dispatch.stage = stage;
        i.dispatch.id = id;
        i.dispatch.authority = runtime_.config().service.authority;
        i.dispatch.boot = runtime_.service().boot;
        i.dispatch.account_sequence = runtime_.engine().sequence();
        i.dispatch.account_digest = runtime_.engine().digest();
        return i;
    }

  public:
    explicit BasicOutboxDispatcher(Runtime& r) : runtime_(r) {
        if (!r.config().service.require_outbox)
            throw std::invalid_argument("Outbox profile required");
    }
    [[nodiscard]] SourceOutcome close(std::uint64_t id, Time now) {
        const auto* a = runtime_.outbox().find(id);
        if (!a)
            return {Status::unknown_order, 0};
        auto i = record(DispatchStage::close, id, now);
        i.dispatch.kind = a->command.kind;
        i.dispatch.reference = a->command.reference;
        i.dispatch.payload_hash = a->command.payload_hash;
        return runtime_.append(i);
    }
    [[nodiscard]] SourceOutcome resolve(std::uint64_t id, Handoff proof, Time now) {
        const auto* a = runtime_.outbox().find(id);
        if (!a)
            return {Status::unknown_order, 0};
        auto i = record(DispatchStage::resolve, id, now);
        i.dispatch.kind = a->command.kind;
        i.dispatch.reference = a->command.reference;
        i.dispatch.payload_hash = a->command.payload_hash;
        i.dispatch.outcome = proof;
        i.dispatch.authority = runtime_.config().account.accounting.reconciliation_source;
        return runtime_.append(i);
    }
    template <class ReadClock, class Guard, class Transport>
    [[nodiscard]] DispatchOutcome send(DispatchKind kind, std::uint64_t reference,
                                       ReadClock&& clock, Guard&& guard, Transport&& transport) {
        DispatchOutcome out{};
        const auto initial = clock();
        auto input = record(DispatchStage::prepare, runtime_.outbox().next_id(), initial);
        input.dispatch.kind = kind;
        input.dispatch.reference = reference;
        const auto command = dispatch_command(runtime_.engine(), kind, reference);
        input.dispatch.payload_hash = command ? command.value.payload_hash : 0;
        input.dispatch.gate = guard(kind);
        const auto prepared = runtime_.append(input);
        out.attempt = input.dispatch.id;
        const auto* a = runtime_.outbox().find(out.attempt);
        if (!a || prepared.source_status != Status::ok || a->phase != DispatchPhase::prepared) {
            out.status = prepared.source_status;
            return out;
        }
        auto result = record(DispatchStage::result, out.attempt, initial);
        result.dispatch.kind = kind;
        result.dispatch.reference = reference;
        result.dispatch.payload_hash = a->command.payload_hash;
        result.dispatch.account_sequence = a->account_sequence;
        result.dispatch.account_digest = a->account_digest;
        out.checked = initial;
        try {
            out.checked = clock();
            result.dispatch.gate = guard(kind);
            if (out.checked.value < runtime_.engine().now().value)
                result.dispatch.gate = Status::invalid;
            if (result.dispatch.gate == Status::ok && kind == DispatchKind::order) {
                if (!runtime_.forecast_market_ready())
                    result.dispatch.gate = Status::unavailable;
                else if (runtime_.service().phase != ServicePhase::admitted ||
                    out.checked.value > runtime_.service().calibration.valid_until.value)
                    result.dispatch.gate = Status::stale;
                else
                    result.dispatch.gate =
                        runtime_.engine().transmission_status(reference, out.checked);
            }
            if (result.dispatch.gate == Status::ok &&
                out.checked.value > a->command.valid_until.value)
                result.dispatch.gate = Status::stale;
            if (result.dispatch.gate == Status::ok) {
                out.called = true;
                const auto receipt = transport(a->command);
                out.outcome = receipt.outcome;
                out.handoff = receipt.at;
            }
        } catch (...) {
            result.dispatch.gate = Status::invalid;
            out.outcome = out.called ? Handoff::uncertain : Handoff::not_sent;
        }
        try {
            out.received = clock();
        } catch (...) {
            out.received = runtime_.engine().now();
            result.dispatch.gate = Status::invalid;
            out.outcome = out.called ? Handoff::uncertain : Handoff::not_sent;
        }
        if (out.received.value < runtime_.engine().now().value) {
            out.received = runtime_.engine().now();
            result.dispatch.gate = Status::invalid;
            out.outcome = out.called ? Handoff::uncertain : Handoff::not_sent;
        }
        result.available = out.received;
        result.dispatch.checked = out.checked;
        result.dispatch.handoff = out.handoff;
        result.dispatch.outcome = out.outcome;
        const auto committed = runtime_.append(result);
        out.status = committed.source_status == Status::ok && result.dispatch.gate != Status::ok
                         ? result.dispatch.gate
                         : committed.source_status;
        a = runtime_.outbox().find(out.attempt);
        out.late = a ? a->late : false;
        return out;
    }
};
using OutboxDispatcher = BasicOutboxDispatcher<DurableRecordedRuntime>;
} // namespace research
