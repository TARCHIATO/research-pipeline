#pragma once
#include "research/outbox_dispatch.hpp"
#include "service_fixture.hpp"
namespace research::qualification {
inline SourceConfig outbox_config(bool parent = false) {
    auto c = service_config(parent);
    c.service.require_outbox = true;
    c.account.accounting = {7, 8, 9};
    return c;
}
inline void insist(bool v, const char* s) {
    if (!v)
        throw std::runtime_error(s);
}
template <class Runtime, class Core, class Append>
Time prime_outbox(Runtime& runtime, Core&& core, Append&& append, bool parent = false) {
    auto owner = std::make_unique<NativeFixture>(native_bridge_config().source,
                                                 service_local({1'000'000'000}));
    const auto initial = owner->latest();
    auto i = service_command(runtime, ServiceKind::boot, {initial.value - 1000});
    insist(append(i).source_status == Status::ok, "Outbox boot");
    i = service_command(runtime, ServiceKind::calibration, {initial.value - 900});
    i.service.calibration = service_calibration(1);
    insist(append(i).source_status == Status::ok, "Outbox clock calibration");
    i = {};
    i.kind = SourceKind::snapshot;
    i.available = {initial.value + 205};
    i.observed = initial;
    insist(owner->snapshot(i.snapshot), "Outbox snapshot");
    service_envelope(i);
    insist(append(i).source_status == Status::ok, "Outbox clocked snapshot");
    i = service_command(runtime, ServiceKind::resume, {initial.value + 205});
    insist(append(i).source_status == Status::ok, "Outbox admission");
    Time last{};
    for (std::size_t n = 0; n < macro_scale_bridge::kWarmupTicks; ++n) {
        const auto t = service_local({1'000'000'000 + n * 1'000'000});
        last = {t.value + 205};
        if (parent && n + 1 == macro_scale_bridge::kWarmupTicks) {
            SourceInput m{};
            m.kind = SourceKind::action;
            m.available = {last.value - 1};
            m.action.kind = EventKind::parent_start;
            m.action.parent = {
                42, 8, core().config().identity, Side::buy, {9}, {last.value + 500'000'000}, false};
            service_envelope(m);
            insist(append(m).source_status == Status::ok, "Outbox parent mandate");
        }
        i = {};
        i.kind = SourceKind::batch;
        i.available = last;
        i.publish = true;
        const auto offset = static_cast<std::int64_t>((n / 100) % 5);
        if (n == 0) {
            i.count = 1;
            i.events[0] = owner->consume();
        } else {
            i.count = 2;
            i.events[0] = owner->replace(true, 9999 + offset, 1000, t);
            i.events[1] = owner->replace(false, 10001 + offset, 100, {t.value + 1});
        }
        service_envelope(i);
        insist(append(i).source_status == Status::ok, "Outbox native warmup");
    }
    insist(core().last_outcome().suggested_delta.value == 4, "Outbox native quota4");
    i = {};
    i.kind = SourceKind::action;
    i.available = {last.value + 1};
    i.action.kind = EventKind::submit;
    i.action.order = {1,
                      core().last_outcome().decision.id,
                      core().config().identity,
                      Side::buy,
                      {4},
                      i.available,
                      parent ? 42U : 0U};
    service_envelope(i);
    insist(append(i).source_status == Status::ok, "Outbox reserved child4");
    insist(core().last_outcome().native_remaining.value == 0, "Quota consumed once");
    return i.available;
}
inline SourceInput dispatch_prepare(const RecordedRuntime& r, const SessionEngine& core, Time t,
                                    DispatchKind kind = DispatchKind::order,
                                    std::uint64_t ref = 1) {
    SourceInput i{};
    i.kind = SourceKind::dispatch;
    i.available = t;
    i.dispatch.id = r.outbox().next_id();
    i.dispatch.authority = 12;
    i.dispatch.boot = r.service().boot;
    i.dispatch.kind = kind;
    i.dispatch.reference = ref;
    i.dispatch.payload_hash = dispatch_command(core, kind, ref).value.payload_hash;
    i.dispatch.account_sequence = core.sequence();
    i.dispatch.account_digest = core.digest();
    return i;
}
} // namespace research::qualification
