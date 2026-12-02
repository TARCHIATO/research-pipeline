#pragma once
#include "native_fixture.hpp"
#include "research/source_journal.hpp"
namespace research::qualification {
inline SourceConfig service_config(bool parent = false) {
    SourceConfig c{native_core_config(),
                   native_composer_config(),
                   {true, 12, {{50'000'000}, {20'000'000}, {1000}, true}, {5'000'000}}};
    c.account.tracking.max_child = {4};
    if (parent) {
        c.account.tracking.mode = Mode::parent_execution;
        c.account.parent.source = 8;
        c.native.hjb.eta_0 = .002;
    }
    return c;
}
inline ClockCalibration service_calibration(std::uint64_t boot, std::uint64_t revision = 1) {
    return {77, boot, revision, 1'000'000, {100}, {0}, {UINT64_MAX}, true};
}
inline Time service_local(Time raw) {
    return {raw.value + 999'900};
}
inline Time service_raw(Time local) {
    return {local.value - 999'900};
}
inline void service_envelope(SourceInput& input, std::uint64_t boot = 1,
                             std::uint64_t revision = 1) {
    input.clock = {boot, 77, revision, input.available, 0, {}};
    if (input.kind == SourceKind::snapshot || input.kind == SourceKind::clocked_snapshot) {
        input.kind = SourceKind::clocked_snapshot;
        input.clock.count = 1;
        input.clock.raw_source[0] = service_raw(input.observed);
    } else if (input.kind == SourceKind::batch || input.kind == SourceKind::clocked_batch) {
        input.kind = SourceKind::clocked_batch;
        input.clock.count = input.count;
        for (std::size_t j = 0; j < input.count; ++j)
            if (input.events[j].record_type ==
                static_cast<std::uint8_t>(core::InterpretationRecordType::NormalizedEvent))
                input.clock.raw_source[j] = service_raw({input.events[j].exchange_timestamp});
    } else if (input.kind == SourceKind::action || input.kind == SourceKind::clocked_action)
        input.kind = SourceKind::clocked_action;
}
template <class Runtime>
SourceInput service_command(const Runtime& r, ServiceKind kind, Time now, std::uint64_t boot = 1) {
    SourceInput i{};
    i.kind = SourceKind::service;
    i.available = now;
    i.service.kind = kind;
    i.service.id = r.service().command + 1;
    i.service.authority = 12;
    i.service.boot = boot;
    i.service.expected_boot = r.service().boot;
    return i;
}
} // namespace research::qualification
