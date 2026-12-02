#pragma once
#include "research/source_journal.hpp"
// Included by source_journal.hpp after RecordedRuntime and SourceInput definitions.
namespace research {
template <class Core, class Emit, class Withdraw>
SourceOutcome RecordedRuntime::apply_dispatch(const SourceInput& input, Core&& core, Emit&& emit,
                                              Withdraw&& withdraw) {
    if (!service_.policy().require_outbox)
        return withdraw(Status::unsupported);
    const auto& r = input.dispatch;
    const auto before_sequence = core().sequence(), before_digest = core().digest();
    const auto fail = [&](Status reason) {
        service_.fault(reason, input.available);
        return withdraw(reason);
    };
    const auto authority = r.stage == DispatchStage::resolve
                               ? core().config().accounting.reconciliation_source
                               : service_.policy().authority;
    if (r.authority != authority || r.boot != service_.view().boot || r.boot == 0)
        return fail(Status::incompatible);
    const auto timer = [&] {
        Event e{};
        e.kind = EventKind::timer;
        e.sequence = core().sequence() + 1;
        e.available = input.available;
        return emit(e);
    };
    std::uint64_t outputs{};
    if (r.stage == DispatchStage::prepare) {
        if (r.account_sequence != before_sequence || r.account_digest != before_digest)
            return fail(Status::conflict);
        auto command = dispatch_command(core(), r.kind, r.reference);
        if (!command || command.value.payload_hash != r.payload_hash)
            return fail(command ? Status::incompatible : command.status);
        (void)timer();
        ++outputs;
        Status allowed = r.gate;
        command.value.valid_until = {UINT64_MAX};
        if (r.kind == DispatchKind::order) {
            (void)service_.expire(input.available);
            if (service_.view().phase != ServicePhase::admitted)
                allowed = Status::unavailable;
            if (!forecast_market_ready())
                allowed = Status::unavailable;
            if (allowed == Status::ok)
                allowed = core().transmission_status(r.reference, input.available);
            const auto deadline = core().transmission_deadline(r.reference);
            if (!deadline)
                allowed = deadline.status;
            else
                command.value.valid_until = {
                    std::min(deadline.value.value, service_.view().calibration.valid_until.value)};
        } else {
            const auto* c = core().cancel(r.reference);
            const auto* o = c ? core().order(c->order_id) : nullptr;
            const auto* d = o ? core().delivery(o->request.id) : nullptr;
            if (!c || !o || !d || c->state != CancelState::requested || c->transmitted ||
                o->state == OrderState::filled || o->state == OrderState::closed ||
                o->state == OrderState::rejected ||
                (!d->transmitted && !d->venue_confirmed &&
                 !outbox_.possible_handoff(o->request.id)))
                allowed = Status::wrong_state;
        }
        const auto status = outbox_.prepare(r, command.value, allowed, input.available,
                                            core().sequence(), core().digest());
        if (status != Status::ok)
            return fail(status);
        if (allowed != Status::ok && r.kind == DispatchKind::order) {
            const auto* o = core().order(r.reference);
            if (o && (o->state == OrderState::submitted || o->state == OrderState::accepted)) {
                Event cancel{};
                cancel.kind = EventKind::cancel_request;
                cancel.reference = r.reference;
                cancel.sequence = core().sequence() + 1;
                cancel.available = input.available;
                (void)emit(cancel);
                ++outputs;
            }
        }
        return {allowed, outputs};
    }
    auto* attempt = outbox_.mutable_find(r.id);
    if (!attempt || attempt->command.kind != r.kind || attempt->command.reference != r.reference ||
        attempt->command.payload_hash != r.payload_hash)
        return fail(Status::incompatible);
    if (r.stage == DispatchStage::result) {
        const auto status = outbox_.finish(r, input.available, service_.view().boot,
                                           before_sequence, before_digest);
        if (status == Status::duplicate)
            return {status, 0};
        if (attempt->phase == DispatchPhase::handed_off) {
            Event fact{};
            fact.kind = r.kind == DispatchKind::order ? EventKind::transmitted
                                                      : EventKind::cancel_transmitted;
            fact.reference = r.reference;
            fact.exchange = r.handoff;
            fact.available = input.available;
            fact.sequence = core().sequence() + 1;
            (void)emit(fact);
            ++outputs;
        }
        (void)service_.expire(input.available);
        if (status != Status::ok || attempt->phase == DispatchPhase::uncertain ||
            r.gate != Status::ok) {
            service_.fault(status == Status::ok
                               ? (r.gate == Status::ok ? Status::unavailable : r.gate)
                               : status,
                           input.available);
            (void)withdraw(service_.view().reason);
            ++outputs;
        }
        (void)timer();
        ++outputs;
        if (service_.view().phase != ServicePhase::admitted && status == Status::ok) {
            (void)withdraw(service_.view().reason == Status::ok ? Status::unavailable
                                                                : service_.view().reason);
            ++outputs;
        }
        return {status, outputs};
    }
    if (r.stage == DispatchStage::resolve) {
        if ((attempt->phase == DispatchPhase::not_sent && r.outcome == Handoff::not_sent) ||
            (attempt->phase == DispatchPhase::observed && r.outcome == Handoff::handed_off))
            return {Status::duplicate, 0};
        if (attempt->phase != DispatchPhase::prepared && attempt->phase != DispatchPhase::uncertain)
            return fail(Status::wrong_state);
        const auto* o = core().order(attempt->command.order.id);
        const auto* d = o ? core().delivery(o->request.id) : nullptr;
        if (!o || !d)
            return fail(Status::unknown_order);
        if (r.outcome == Handoff::not_sent) {
            const auto* c = r.kind == DispatchKind::cancel ? core().cancel(r.reference) : nullptr;
            if ((r.kind == DispatchKind::order &&
                 (d->transmitted || d->venue_confirmed || o->filled.value != 0)) ||
                (r.kind == DispatchKind::cancel &&
                 (!c || c->transmitted || c->state != CancelState::requested)))
                return fail(Status::conflict);
            outbox_.set_phase(*attempt, DispatchPhase::not_sent);
        } else if (r.outcome == Handoff::handed_off)
            outbox_.set_phase(*attempt, DispatchPhase::observed);
        else
            return fail(Status::invalid);
        attempt->reason = Status::ok;
        attempt->received = input.available;
        (void)timer();
        return {Status::ok, 1};
    }
    if (r.stage == DispatchStage::close) {
        if (attempt->phase == DispatchPhase::closed)
            return {Status::duplicate, 0};
        if (r.kind != DispatchKind::order ||
            (attempt->phase != DispatchPhase::blocked && attempt->phase != DispatchPhase::not_sent))
            return fail(Status::wrong_state);
        const auto* o = core().order(attempt->command.order.id);
        const auto* d = o ? core().delivery(o->request.id) : nullptr;
        if (!o || !d || o->filled.value != 0 || d->transmitted || d->venue_confirmed ||
            outbox_.possible_handoff(o->request.id))
            return fail(Status::conflict);
        Event closed{};
        closed.kind = EventKind::order_closure;
        closed.sequence = core().sequence() + 1;
        closed.available = input.available;
        closed.closure = {r.id | (UINT64_C(1) << 63),
                          core().config().accounting.reconciliation_source,
                          o->request.id,
                          core().config().identity,
                          {},
                          input.available,
                          input.available};
        const auto outcome = emit(closed);
        if (outcome.status == Status::ok) {
            outbox_.settle_closed(o->request.id);
            attempt->received = input.available;
        }
        return {outcome.status, 1};
    }
    return fail(Status::invalid);
}
} // namespace research
