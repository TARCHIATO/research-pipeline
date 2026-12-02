#pragma once
#include "outbox_fixture.hpp"
#include "risk_runtime_fixture.hpp"
#include <vector>
namespace research::qualification {
inline SourceConfig producer_config(bool guarded = false, bool declared = false) {
    auto c = outbox_config();
    if (!guarded)
        c.service = {};
    c.account.cost_runtime = {true, 901, 1, {0}, {UINT64_MAX}, c.account.forecast.horizon, {}};
    c.account.cost_runtime.model.fee_per_asset = c.account.fee_per_asset;
    c.account.risk_control = risk_config().risk_control;
    auto& b = c.account.risk_control.budget;
    b.identity = c.account.identity;
    b.risk_horizon = c.account.forecast.horizon;
    b.input_ttl = {100'000'000};
    b.liquidation_horizon = {5'000'000'000};
    c.risk_producer.enabled = true;
    c.risk_producer.provenance[0] = 37;
    auto& e = c.risk_producer.estimator;
    e.identity = c.account.identity;
    e.window = 4;
    e.minimum_returns = 2;
    e.cadence = {1'000'000};
    e.risk_horizon = b.risk_horizon;
    e.liquidation_horizon = b.liquidation_horizon;
    e.ttl = {10'000'000};
    e.fee_per_asset = c.account.fee_per_asset;
    if (declared) {
        e.volume_mode = risk_estimator::VolumeMode::declared_scenario;
        e.declared_volume = {1000};
    }
    return c;
}
class ProducerFixture final {
  public:
    SourceConfig config;
    std::unique_ptr<NativeFixture> owner;
    std::unique_ptr<RecordedRuntime> runtime;
    std::unique_ptr<SessionEngine> engine;
    std::vector<SourceInput> inputs;
    std::vector<Event> events;
    std::vector<std::uint64_t> digests;
    Time quote_time{1'001'000'105};
    explicit ProducerFixture(bool guarded = false, bool declared = false)
        : config(producer_config(guarded, declared)), owner(std::make_unique<NativeFixture>()),
          runtime(std::make_unique<RecordedRuntime>(config)),
          engine(std::make_unique<SessionEngine>(config.account)) {
        if (guarded) {
            auto boot = service_command(*runtime, ServiceKind::boot, {999'999'000});
            (void)append(boot);
            auto cal = service_command(*runtime, ServiceKind::calibration, {999'999'100});
            cal.service.calibration = service_calibration(1);
            (void)append(cal);
        }
        SourceInput i{};
        i.kind = SourceKind::snapshot;
        i.available = {1'000'000'105};
        i.observed = owner->latest();
        insist(owner->snapshot(i.snapshot), "producer snapshot");
        if (guarded)
            service_envelope(i);
        insist(append(i).source_status == Status::ok, "producer source snapshot");
        if (guarded) {
            auto resume = service_command(*runtime, ServiceKind::resume, i.available);
            insist(append(resume).source_status == Status::ok, "producer resume");
        }
        market(true);
    }
    SourceOutcome append(SourceInput i) {
        i.sequence = inputs.size() + 1;
        const auto wire = encode_source_input(i);
        insist(static_cast<bool>(wire), "producer input encode");
        const auto canonical = decode_source_input(wire.value.view());
        insist(static_cast<bool>(canonical), "producer input decode");
        inputs.push_back(canonical.value);
        return runtime->apply(
            canonical.value, [&]() -> const SessionEngine& { return *engine; },
            [&](const Event& e) {
                events.push_back(e);
                const auto result = engine->apply(e);
                insist(result.consumed, "producer consumed");
                digests.push_back(engine->digest());
                return result;
            });
    }
    void market(bool marker = false) {
        SourceInput i{};
        i.kind = SourceKind::batch;
        i.available = quote_time;
        i.count = 1;
        i.publish = true;
        const auto offset = static_cast<std::int64_t>((quote_time.value / 1'000'000) % 3);
        i.events[0] = marker ? owner->consume()
                             : owner->replace(true, 9999 - offset, 1000, {quote_time.value - 105});
        if (config.service.required)
            service_envelope(i);
        const auto result = append(i);
        if (result.source_status != Status::ok)
            throw std::runtime_error("producer source batch status=" +
                                     std::to_string(static_cast<unsigned>(result.source_status)));
        insist(engine->observation() != nullptr, "producer published quote");
    }
    SourceOutcome risk(bool restart = false, bool complete = true, Quantity volume = {10}) {
        SourceInput i{};
        i.kind = restart ? SourceKind::risk_restart : SourceKind::risk_sample;
        i.available = {quote_time.value + 1};
        i.risk_interval_begin = {quote_time.value - config.risk_producer.estimator.cadence.value};
        i.risk_interval_volume = volume;
        i.risk_volume_complete = complete;
        if (config.service.required)
            service_envelope(i);
        return append(i);
    }
    SourceOutcome next(bool complete = true, Quantity volume = {10}) {
        quote_time.value += config.risk_producer.estimator.cadence.value;
        market();
        return risk(false, complete, volume);
    }
};
} // namespace research::qualification
