#include "research/outbox.hpp"
#include "research/session.hpp"
#include <bit>
namespace research {
Result<DispatchCommand> dispatch_command(const SessionEngine& core, DispatchKind kind,
                                         std::uint64_t ref) noexcept {
    const auto* cancel = kind == DispatchKind::cancel ? core.cancel(ref) : nullptr;
    const auto* order = core.order(kind == DispatchKind::cancel && cancel ? cancel->order_id : ref);
    if (!order || (kind == DispatchKind::cancel && !cancel))
        return {{}, Status::unknown_order};
    DispatchCommand c{};
    c.kind = kind;
    c.reference = ref;
    c.order = order->request;
    if (kind == DispatchKind::order) {
        c.limit = order->reserve_price;
        c.maximum_fee_per_asset = order->reserve_fee;
    } else {
        c.cancel_requested = cancel->requested;
        c.tif = DispatchTif::none;
    }
    Event e{};
    e.kind = EventKind::submit;
    e.order = c.order;
    e.available = c.order.sent;
    const auto wire = encode_event(e);
    if (!wire)
        return {{}, wire.status};
    std::array<std::byte, 48> tail{};
    std::size_t at{};
    const auto put = [&](std::uint64_t n) noexcept {
        for (unsigned j = 0; j < 8; ++j)
            tail[at++] = static_cast<std::byte>((n >> (j * 8)) & 255U);
    };
    put(static_cast<std::uint64_t>(kind));
    put(ref);
    put(std::bit_cast<std::uint64_t>(c.limit.value));
    put(std::bit_cast<std::uint64_t>(c.maximum_fee_per_asset.value));
    put(c.cancel_requested.value);
    put(static_cast<std::uint64_t>(c.tif));
    c.payload_hash = crc64(tail, crc64(wire.value.view()));
    return {c, Status::ok};
}
const DispatchAttempt* OutboxBook::latest(DispatchKind kind, std::uint64_t ref) const noexcept {
    const auto* id = kind == DispatchKind::order ? orders_.find(ref) : cancels_.find(ref);
    return id ? attempts_.find(*id) : nullptr;
}
Status OutboxBook::prepare(const DispatchRecord& r, const DispatchCommand& c, Status allowed,
                           Time now, std::uint64_t seq, std::uint64_t digest) noexcept {
    if (counter_ >= (UINT64_C(1) << 63) - 1 || r.id != counter_ + 1)
        return Status::incompatible;
    const auto* previous = latest(r.kind, r.reference);
    if (previous && previous->phase != DispatchPhase::not_sent)
        return Status::wrong_state;
    if (!attempts_.has_room() ||
        (r.kind == DispatchKind::order && !orders_.find(r.reference) && !orders_.has_room()) ||
        (r.kind == DispatchKind::cancel && !cancels_.find(r.reference) && !cancels_.has_room()))
        return Status::capacity;
    auto command = c;
    command.attempt = r.id;
    DispatchAttempt a{command,
                      r.boot,
                      seq,
                      digest,
                      allowed == Status::ok ? DispatchPhase::prepared : DispatchPhase::blocked,
                      allowed,
                      now,
                      {},
                      {},
                      {},
                      false};
    if (!attempts_.insert(r.id, a))
        return Status::capacity;
    if (r.kind == DispatchKind::order) {
        auto* old = orders_.find(r.reference);
        if (old)
            *old = r.id;
        else
            (void)orders_.insert(r.reference, r.id);
    } else {
        auto* old = cancels_.find(r.reference);
        if (old)
            *old = r.id;
        else
            (void)cancels_.insert(r.reference, r.id);
    }
    ++phase_counts_[static_cast<std::size_t>(a.phase)];
    counter_ = r.id;
    return Status::ok;
}
Status OutboxBook::finish(const DispatchRecord& r, Time now, std::uint64_t boot, std::uint64_t seq,
                          std::uint64_t digest) noexcept {
    auto* a = attempts_.find(r.id);
    if (!a)
        return Status::unknown_order;
    if (a->phase != DispatchPhase::prepared) {
        const bool same = r.checked == a->checked && r.handoff == a->handoff;
        if (same &&
            ((r.outcome == Handoff::not_sent && a->phase == DispatchPhase::not_sent) ||
             (r.outcome == Handoff::handed_off && a->handoff.value != 0 &&
              (a->phase == DispatchPhase::handed_off || a->phase == DispatchPhase::observed))))
            return Status::duplicate;
        return Status::wrong_state;
    }
    if (r.boot != boot || r.boot != a->boot || r.kind != a->command.kind ||
        r.reference != a->command.reference || r.payload_hash != a->command.payload_hash ||
        r.account_sequence != seq || r.account_digest != digest || seq != a->account_sequence ||
        digest != a->account_digest || r.checked.value < a->prepared.value ||
        r.checked.value > now.value) {
        set_phase(*a, DispatchPhase::uncertain);
        a->reason = Status::conflict;
        a->received = now;
        return Status::conflict;
    }
    a->checked = r.checked;
    a->handoff = r.handoff;
    a->received = now;
    a->reason = r.gate;
    if (r.outcome == Handoff::not_sent && r.handoff.value == 0) {
        set_phase(*a, DispatchPhase::not_sent);
        return Status::ok;
    }
    if (r.outcome != Handoff::handed_off || r.gate != Status::ok ||
        r.checked.value > a->command.valid_until.value || r.handoff.value < r.checked.value ||
        r.handoff.value > now.value) {
        set_phase(*a, DispatchPhase::uncertain);
        a->reason = r.gate == Status::ok ? Status::invalid : r.gate;
        return Status::unavailable;
    }
    set_phase(*a, DispatchPhase::handed_off);
    a->late = r.handoff.value > a->command.valid_until.value;
    return a->late ? Status::stale : Status::ok;
}
void OutboxBook::restart() noexcept {
    attempts_.for_each([&](std::uint64_t id, const DispatchAttempt& old) noexcept {
        if (old.phase == DispatchPhase::prepared) {
            auto* a = mutable_find(id);
            set_phase(*a, DispatchPhase::uncertain);
            a->reason = Status::unavailable;
        }
    });
}
bool OutboxBook::possible_handoff(std::uint64_t order) const noexcept {
    // A new attempt is admitted only after a definite not_sent result. Therefore
    // every earlier attempt is proven unsent; the latest reference is sufficient.
    const auto* a = latest(DispatchKind::order, order);
    return a && (a->phase == DispatchPhase::prepared || a->phase == DispatchPhase::uncertain ||
                 a->phase == DispatchPhase::handed_off || a->phase == DispatchPhase::observed);
}
bool OutboxBook::observe(const Event& e, Status status) noexcept {
    if (status != Status::ok)
        return false;
    if (e.kind == EventKind::account_reconciliation && status == Status::ok &&
        e.sequence > contradiction_event_) {
        contradictions_ = 0;
        return false;
    }
    if (e.kind == EventKind::order_closure && status == Status::ok) {
        settle_closed(e.closure.order_id);
        return false;
    }
    DispatchKind kind = DispatchKind::order;
    std::uint64_t ref{};
    if (e.kind == EventKind::accepted || e.kind == EventKind::rejected)
        ref = e.reference;
    else if (e.kind == EventKind::fill)
        ref = e.fill.order_id;
    else if (e.kind == EventKind::cancel_accepted || e.kind == EventKind::cancel_rejected) {
        kind = DispatchKind::cancel;
        ref = e.reference;
    } else
        return false;
    const auto* latest_attempt = latest(kind, ref);
    if (!latest_attempt) {
        if (contradictions_ != UINT64_MAX)
            ++contradictions_;
        contradiction_event_ = e.sequence;
        return true;
    }
    auto* a = mutable_find(latest_attempt->command.attempt);
    bool conflict{};
    if (a->phase == DispatchPhase::not_sent || a->phase == DispatchPhase::blocked ||
        a->phase == DispatchPhase::closed)
        conflict = true;
    if (e.kind == EventKind::fill) {
        const auto limit = a->command.limit.value;
        if ((a->command.order.side == Side::buy && e.fill.price.value > limit) ||
            (a->command.order.side == Side::sell && e.fill.price.value < limit))
            conflict = true;
        std::int64_t bound{};
        if (!checked_mul(a->command.maximum_fee_per_asset.value, e.fill.quantity.value, bound) ||
            e.fill.fees.value > bound)
            conflict = true;
    }
    set_phase(*a, DispatchPhase::observed);
    if (conflict) {
        if (contradictions_ != UINT64_MAX)
            ++contradictions_;
        a->reason = Status::conflict;
        contradiction_event_ = e.sequence;
    }
    return conflict;
}
void OutboxBook::settle_closed(std::uint64_t order) noexcept {
    attempts_.for_each([&](std::uint64_t id, const DispatchAttempt& old) noexcept {
        if (old.command.order.id == order) {
            auto* a = mutable_find(id);
            set_phase(*a, DispatchPhase::closed);
        }
    });
}
OutboxView OutboxBook::view() const noexcept {
    return {counter_,         phase_counts_[0], phase_counts_[1],
            phase_counts_[2], phase_counts_[3], phase_counts_[4],
            phase_counts_[5], phase_counts_[6], contradictions_};
}
} // namespace research
