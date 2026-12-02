#pragma once
#include "outbox_fixture.hpp"
#include "research/sha256.hpp"
#include <cmath>
#include <fstream>
#include <vector>
namespace research::qualification {
// Hand-authored synthetic wiring artifact. Counts and coefficients are fixture
// declarations, not empirical estimates or evidence of a profitable model.
inline SourceConfig forecast_native_config(bool guarded = false) {
    auto c = outbox_config();
    if (!guarded)
        c.service = {};
    learning::Model m{};
    m.config.split = {{600'000'000}, {700'000'000}, {800'000'000}, {0}};
    m.config.labels.latency = c.account.order_latency;
    m.config.labels.horizon = c.account.forecast.horizon;
    m.config.tick = {10'000};
    m.config.available = {500'000'000};
    m.normalizer = {1,
                    {0, 2, 0, std::log(1100.)},
                    {1, 1, 1, 1},
                    1024,
                    {400'000'000},
                    m.config.split.validation_begin,
                    Status::ok};
    m.intercept = .1;
    m.coefficients = {.1, 0, .01, 0};
    m.global = {1024, .000001, -.01, 0, .01};
    m.by_sign = {{{512, .000001, -.01, 0, .01}, {512, .000001, -.01, 0, .01}}};
    m.status = Status::ok;
    const auto artifact = learning::encode_model(m);
    insist(!artifact.empty() && artifact.size() <= c.forecast.model.size(), "fixture artifact");
    c.account.published_forecast = {true,
                                    false,
                                    81,
                                    m.config.version,
                                    128,
                                    provenance::sha256(artifact),
                                    m.config.available,
                                    c.account.order_latency,
                                    m.config.tick,
                                    true};
    c.forecast.enabled = true;
    c.forecast.model_size = static_cast<std::uint16_t>(artifact.size());
    std::copy(artifact.begin(), artifact.end(), c.forecast.model.begin());
    return c;
}
class ForecastNative final {
  public:
    SourceConfig config;
    std::unique_ptr<NativeFixture> owner;
    std::unique_ptr<RecordedRuntime> runtime;
    std::unique_ptr<SessionEngine> engine;
    std::vector<SourceInput> inputs;
    std::vector<Event> events;
    Time time{1'001'000'105};
    explicit ForecastNative(SourceConfig c = forecast_native_config())
        : config(c), owner(std::make_unique<NativeFixture>()),
          runtime(std::make_unique<RecordedRuntime>(config)),
          engine(std::make_unique<SessionEngine>(config.account)) {
        insist(engine->valid_config(), "native Forecast account");
        SourceInput i{};
        i.kind = SourceKind::snapshot;
        i.available = {1'000'000'105};
        i.observed = owner->latest();
        insist(owner->snapshot(i.snapshot), "Forecast snapshot");
        insist(append(i).source_status == Status::ok, "Forecast bootstrap");
    }
    SourceOutcome append(SourceInput i) {
        i.sequence = inputs.size() + 1;
        const auto wire = encode_source_input(i);
        insist(static_cast<bool>(wire), "Forecast source encode");
        const auto canonical = decode_source_input(wire.value.view());
        insist(static_cast<bool>(canonical), "Forecast source decode");
        inputs.push_back(canonical.value);
        return runtime->apply(
            canonical.value, [&]() -> const SessionEngine& { return *engine; },
            [&](const Event& e) {
                events.push_back(e);
                const auto out = engine->apply(e);
                insist(out.consumed, "Forecast consumed");
                return out;
            });
    }
    void market(std::uint64_t size = 1000, bool publish = true) {
        SourceInput i{};
        i.kind = SourceKind::batch;
        i.available = time;
        i.count = 1;
        i.publish = publish;
        i.events[0] = inputs.size() == 1 ? owner->consume()
                                         : owner->replace(true, 9999, size, {time.value - 105});
        insist(append(i).source_status == Status::ok, "Forecast market");
        time.value += 1'000'000;
    }
};
inline Time prime_forecast(DurableRecordedRuntime& r, NativeFixture& owner) {
    const auto initial = owner.latest();
    auto append = [&](SourceInput i) { return r.append(i); };
    auto i = service_command(r, ServiceKind::boot, {initial.value - 1000});
    insist(append(i).source_status == Status::ok, "Forecast boot");
    i = service_command(r, ServiceKind::calibration, {initial.value - 900});
    i.service.calibration = service_calibration(1);
    insist(append(i).source_status == Status::ok, "Forecast calibration");
    i = {};
    i.kind = SourceKind::snapshot;
    i.available = {initial.value + 205};
    i.observed = initial;
    insist(owner.snapshot(i.snapshot), "Forecast native snapshot");
    service_envelope(i);
    insist(append(i).source_status == Status::ok, "Forecast clocked snapshot");
    i = service_command(r, ServiceKind::resume, i.available);
    insist(append(i).source_status == Status::ok, "Forecast resume");
    Time last{};
    for (std::size_t n = 0; n < macro_scale_bridge::kWarmupTicks; ++n) {
        const auto t = service_local({1'000'000'000 + n * 1'000'000});
        last = {t.value + 205};
        i = {};
        i.kind = SourceKind::batch;
        i.available = last;
        i.publish = true;
        if (n == 0) {
            i.count = 1;
            i.events[0] = owner.consume();
        } else {
            const auto offset = static_cast<std::int64_t>((n / 100) % 5);
            i.count = 2;
            i.events[0] = owner.replace(true, 9999 + offset, 1000, t);
            i.events[1] = owner.replace(false, 10001 + offset, 100, {t.value + 1});
        }
        service_envelope(i);
        insist(append(i).source_status == Status::ok, "Forecast warmup");
    }
    insist(r.engine().last_outcome().suggested_delta.value == 4, "Forecast native quota");
    i = {};
    i.kind = SourceKind::action;
    i.available = {last.value + 1};
    i.action.kind = EventKind::submit;
    i.action.order = {1,
                      r.engine().last_outcome().decision.id,
                      r.config().account.identity,
                      Side::buy,
                      {4},
                      i.available,
                      0};
    service_envelope(i);
    insist(append(i).source_status == Status::ok, "Forecast reservation");
    return i.available;
}
inline SourceInput forecast_dirty(NativeFixture& owner, Time now) {
    SourceInput i{};
    i.kind = SourceKind::batch;
    i.available = now;
    i.count = 1;
    i.publish = false;
    i.events[0] = owner.replace(true, 9999, 950, {now.value - 105});
    service_envelope(i);
    return i;
}
inline std::string forecast_bytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    insist(static_cast<bool>(in), "read Forecast artifact");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
} // namespace research::qualification
