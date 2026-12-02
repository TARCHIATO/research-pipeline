#include "../scenarios/forecast_native_fixture.hpp"
#include "../scenarios/producer_fixture.hpp"
#include <chrono>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace {
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void contract() {
    auto c = forecast_native_config();
    CHECK(native_forecast::validate(c.forecast, c.account) == Status::ok);
    CHECK(learning::ForecastPublisher(c.forecast.artifact(), c.account).ready());
    c.account.published_forecast.native_enabled = false;
    CHECK(!SessionEngine(c.account).valid_config());
    CHECK(!learning::ForecastPublisher(c.forecast.artifact(), c.account).ready());
    CHECK(!encode_source_config(c));
    c = forecast_native_config();
    c.account.published_forecast.enabled = false;
    CHECK(!SessionEngine(c.account).valid_config());
    CHECK(!encode_config(c.account));
    c = forecast_native_config();
    c.account.native_control.required = false;
    CHECK(!SessionEngine(c.account).valid_config());
    CHECK(!encode_source_config(c));
    c = forecast_native_config();
    c.account.tracking.mode = Mode::parent_execution;
    CHECK(!encode_source_config(c));
    c = forecast_native_config();
    c.forecast.model[0] ^= 1;
    CHECK(!encode_source_config(c));
    c = forecast_native_config();
    c.forecast.model[c.forecast.model_size] = 'x';
    CHECK(!encode_source_config(c));
    c = forecast_native_config();
    c.forecast.model_size = UINT16_MAX;
    CHECK(!encode_source_config(c));
}
void codec() {
    const auto c = forecast_native_config();
    const auto a = encode_config(c.account);
    CHECK(a);
    CHECK(a.value.bytes[0] == std::byte{18});
    const auto ac = decode_config(a.value.view());
    CHECK(ac);
    CHECK(ac.value.published_forecast.native_enabled);
    CHECK(encode_config(ac.value).value.bytes == a.value.bytes);
    const auto b = encode_source_config(c);
    CHECK(b);
    CHECK(b.value.bytes[0] == std::byte{9});
    const auto back = decode_source_config(b.value.view());
    CHECK(back);
    CHECK(back.value.forecast.artifact() == c.forecast.artifact());
    CHECK(encode_source_config(back.value).value.bytes == b.value.bytes);
    for (std::size_t n = 0; n < b.value.size; ++n)
        CHECK(!decode_source_config(b.value.view().first(n)));
    for (std::size_t n = 0; n < a.value.size; ++n)
        CHECK(!decode_config(a.value.view().first(n)));
    auto extra = b.value;
    extra.bytes[extra.size++] = std::byte{0};
    CHECK(!decode_source_config(extra.view()));
    auto nested = a.value;
    nested.bytes[6] = std::byte{18};
    CHECK(!decode_config(nested.view()));
    auto old = c.account;
    old.published_forecast.native_enabled = false;
    CHECK(!decode_config(encode_config(old).value.view()).value.published_forecast.native_enabled);
    SourceInput i{};
    i.kind = SourceKind::action;
    i.action.kind = EventKind::forecast;
    CHECK(!encode_source_input(i));
}
void features() {
    ForecastNative f;
    f.market();
    auto s = *f.runtime->forecast_state();
    CHECK(s.feature_reset && s.features.ofi_event.value == 0);
    CHECK(s.publication.origin == ForecastOrigin::learned);
    f.market(900);
    s = *f.runtime->forecast_state();
    CHECK(!s.feature_reset && s.features.ofi_event.value == -100);
    CHECK(s.features.ofi_since_snapshot.value == -100 && s.publications == 2);
    f.market(950);
    s = *f.runtime->forecast_state();
    CHECK(s.features.ofi_event.value == 50 && s.features.ofi_since_snapshot.value == -50);
    CHECK(std::abs(s.publication.mean - (.1 + .1 * (850. / 1050.) + .01 * (50. / 1050.))) < 1e-15);
}
void flow() {
    ForecastNative f;
    f.market();
    f.market(900);
    for (std::size_t n = 0; n < f.events.size(); ++n) {
        const auto& e = f.events[n];
        if (e.kind != EventKind::observation)
            continue;
        CHECK(n + 2 < f.events.size());
        const auto& p = f.events[n + 1];
        const auto& v = f.events[n + 2];
        CHECK(p.kind == EventKind::forecast && p.forecast.based_on_event == e.sequence);
        CHECK(p.forecast.basis == e.observation.stamp && p.available == e.available);
        CHECK(v.kind == EventKind::native_control && v.native.based_on_event == p.sequence);
    }
    CHECK(f.engine->last_outcome().decision.id == 2);
    CHECK(f.engine->last_outcome().decision.target.value == 10);
    CHECK(!f.engine->last_outcome().permission.may_increase); // M3 warmup still binding
}
void causality() {
    auto c = forecast_native_config();
    native_forecast::Producer p(c.forecast, c.account);
    Observation q{{c.account.identity, 1, {1'000'000'000}, {1'000'000'000}, Quality::valid, true},
                  {99'990'000},
                  {100'010'000},
                  {1000},
                  {100}};
    auto z = p.observe(p.adapt(q), q.stamp.available, 1);
    CHECK(z.origin == ForecastOrigin::absent && p.state().snapshot_required);
    p.snapshot();
    q = p.adapt(q);
    z = p.observe(q, q.stamp.available, 1);
    CHECK(z.origin == ForecastOrigin::learned);
    q.stamp.sequence += 2;
    q.stamp.available.value++;
    q.stamp.full_snapshot = false;
    CHECK(p.observe(q, q.stamp.available, 4).origin == ForecastOrigin::absent);
    CHECK(p.state().snapshot_required);
    q.stamp.sequence++;
    q.stamp.full_snapshot = true;
    CHECK(p.observe(p.adapt(q), q.stamp.available, 6).origin == ForecastOrigin::absent);
    p.snapshot();
    CHECK(p.observe(p.adapt(q), q.stamp.available, 8).origin == ForecastOrigin::learned);
}
void barriers() {
    ForecastNative f;
    f.market();
    const auto old = f.runtime->forecast_state()->publications;
    SourceInput i{};
    i.kind = SourceKind::timer;
    i.available = {f.time.value - 1};
    (void)f.append(i);
    CHECK(f.runtime->forecast_state()->publications == old);
    i = {};
    i.kind = SourceKind::transition;
    i.available = f.time;
    CHECK(f.append(i).source_status == Status::incompatible);
    // New snapshot resets only the OFI history; no old snapshot is silently invented.
    i = {};
    i.kind = SourceKind::snapshot;
    i.available = f.time;
    i.observed = f.owner->latest();
    CHECK(f.owner->snapshot(i.snapshot));
    CHECK(f.append(i).source_status == Status::ok);
    f.time.value += 1'000'000;
    f.market(800);
    CHECK(f.runtime->forecast_state()->feature_reset);
    CHECK(f.runtime->forecast_state()->features.ofi_event.value == 0);
    i = {};
    i.kind = SourceKind::batch;
    i.available = f.time;
    i.count = 1;
    i.publish = true;
    i.events[0] = f.owner->replace(true, 9999, 700, {f.time.value - 105});
    i.events[0].feed_sequence += 10;
    CHECK(f.append(i).source_status != Status::ok);
    CHECK(f.runtime->forecast_state()->snapshot_required);
    CHECK(!f.runtime->admission(*f.engine, f.time).intent.may_increase);
}
void fallback() {
    auto c = forecast_native_config();
    c.account.published_forecast.minimum_support = 2048;
    ForecastNative missing(c);
    missing.market();
    CHECK(missing.engine->last_outcome().forecast.origin == ForecastOrigin::absent);
    CHECK(missing.engine->last_outcome().decision.id == 0);
    c.account.published_forecast.allow_zero_reference = true;
    ForecastNative zero(c);
    zero.market();
    CHECK(zero.runtime->forecast_state()->publication.origin == ForecastOrigin::zero_reference);
    CHECK(zero.engine->last_outcome().decision.target.value == 0);
    CHECK(!zero.engine->last_outcome().permission.may_increase);
}
void expiry() {
    ForecastNative f;
    f.market();
    const auto s = *f.runtime->forecast_state();
    SourceInput i{};
    i.kind = SourceKind::timer;
    i.available = {s.publication.valid_until.value + 1};
    (void)f.append(i);
    CHECK(f.runtime->forecast_state()->publications == s.publications);
    CHECK(f.runtime->forecast_state()->publication.valid_until == s.publication.valid_until);
    CHECK(!f.runtime->admission(*f.engine, i.available).intent.may_increase);
}
void recovery(const std::filesystem::path& dir) {
    ForecastNative f;
    f.market();
    f.market(900);
    f.market(950);
    auto source = SourceJournal::create(dir / "source.journal", f.config);
    for (const auto& i : f.inputs)
        source->append(i);
    source.reset();
    for (std::size_t n = 0; n <= f.events.size(); ++n) {
        const auto path = dir / ("prefix-" + std::to_string(n) + ".journal");
        auto account = DurableSession::create(path, f.config.account);
        for (std::size_t j = 0; j < n; ++j)
            (void)account->append(f.events[j]);
        account.reset();
        auto cold = DurableRecordedRuntime::open(dir / "source.journal", path);
        CHECK(cold->engine().digest() == f.engine->digest());
        CHECK(cold->engine().sequence() == f.engine->sequence());
        CHECK(cold->forecast_state()->features == f.runtime->forecast_state()->features);
        CHECK(cold->forecast_state()->publication == f.runtime->forecast_state()->publication);
    }
    std::cout << "journals=" << dir << " prefixes=" << f.events.size() + 1 << '\n';
}
void native(const std::filesystem::path& dir, unsigned variant) {
    const auto c = forecast_native_config(true);
    auto r = DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal", c);
    auto owner = std::make_unique<NativeFixture>(native_bridge_config().source,
                                                 service_local({1'000'000'000}));
    const auto last = prime_forecast(*r, *owner);
    CHECK(r->forecast_state()->publication.origin == ForecastOrigin::learned);
    CHECK(r->engine().last_outcome().decision.target.value == 10);
    if (variant == 1) {
        // A rejected native export must close both native and learned admission.
        auto i = forecast_dirty(*owner, {last.value + 1});
        i.events[0].feed_sequence += 10;
        CHECK(r->append(i).source_status != Status::ok);
    }
    OutboxDispatcher d(*r);
    Time t{last.value + 2};
    bool called = false;
    if (variant == 2) {
        CHECK(r->append(forecast_dirty(*owner, t)).source_status == Status::ok);
        CHECK(!r->admission(t).intent.may_increase);
    }
    unsigned clocks{};
    const auto sent = d.send(
        DispatchKind::order, 1,
        [&] {
            if (++clocks == 2 && variant == 3)
                CHECK(r->append(forecast_dirty(*owner, t)).source_status == Status::ok);
            return t;
        },
        [](DispatchKind) { return Status::ok; },
        [&](const DispatchCommand& cmd) {
            called = true;
            CHECK(cmd.order.quantity.value == 4);
            return TransportResult{Handoff::handed_off, t};
        });
    CHECK(called == (variant == 0));
    CHECK(sent.called == (variant == 0));
    if (variant == 0) {
        CHECK(sent.status == Status::ok);
        SourceInput fill{};
        fill.kind = SourceKind::action;
        fill.available = {t.value + 1};
        fill.action.kind = EventKind::fill;
        fill.action.fill = {
            1,      1, c.account.identity, {2}, {r->engine().observation()->ask.value},
            {2000}, t, fill.available};
        service_envelope(fill);
        CHECK(r->append(fill).source_status == Status::ok);
        CHECK(r->engine().account().position.value == 2);
    }
    const auto digest = r->engine().digest();
    const auto sequence = r->engine().sequence();
    r.reset();
    auto cold = DurableRecordedRuntime::open(dir / "source.journal", dir / "cold.account");
    CHECK(cold->engine().digest() == digest && cold->engine().sequence() == sequence);
    CHECK(cold->requires_boot());
    CHECK(forecast_bytes(dir / "account.journal") == forecast_bytes(dir / "cold.account"));
    std::cout << "journals=" << dir << '\n';
}
void risk() {
    auto c = producer_config(false, true);
    const auto f = forecast_native_config();
    c.forecast = f.forecast;
    c.account.published_forecast = f.account.published_forecast;
    ForecastNative d(c);
    d.market();
    d.market(900);
    SourceInput i{};
    i.kind = SourceKind::risk_restart;
    i.available = {d.time.value - 999'999};
    CHECK(d.append(i).source_status == Status::unavailable);
    // A complete native image remains a valid risk-restart anchor after OFI began.
    CHECK(!d.runtime->forecast_state()->feature_reset);
    CHECK(d.engine->observation()->stamp.full_snapshot);
    for (unsigned n = 0; n < 3; ++n) {
        d.market(950 + n);
        i = {};
        i.kind = SourceKind::risk_sample;
        i.available = {d.time.value - 999'999};
        i.risk_interval_begin = {d.engine->observation()->stamp.available.value - 1'000'000};
        const auto out = d.append(i);
        CHECK(out.source_status == (n == 0 ? Status::unavailable : Status::ok));
    }
    CHECK(d.engine->last_outcome().risk_version >= 1);
    CHECK(d.runtime->forecast_state()->publication.origin == ForecastOrigin::learned);
}
void corruption(const std::filesystem::path& dir) {
    ForecastNative f;
    f.market();
    {
        auto r = DurableRecordedRuntime::create(dir / "source.journal", dir / "account.journal",
                                                f.config);
        for (const auto& i : f.inputs)
            (void)r->append(i);
    }
    auto bytes = forecast_bytes(dir / "source.journal");
    bytes[bytes.find("RPFORECAST001") + 20] ^= 1;
    {
        std::ofstream o(dir / "damaged.source", std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    bool rejected = false;
    try {
        auto r = DurableRecordedRuntime::open(dir / "damaged.source", dir / "unused.account");
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected);
    // A divergent account prefix cannot be trusted merely because it is CRC-valid.
    {
        auto a = DurableSession::create(dir / "wrong.account", f.config.account);
        auto e = f.events[0];
        e.native.valid_until.value++;
        (void)a->append(e);
    }
    rejected = false;
    try {
        auto r = DurableRecordedRuntime::open(dir / "source.journal", dir / "wrong.account");
    } catch (const JournalError&) {
        rejected = true;
    }
    CHECK(rejected);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            return 2;
        const std::string group = argv[1];
        const auto dir =
            std::filesystem::path(argv[2]) /
            (group + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
        if (group == "contract")
            contract();
        else if (group == "codec")
            codec();
        else if (group == "features")
            features();
        else if (group == "flow")
            flow();
        else if (group == "causality")
            causality();
        else if (group == "barriers")
            barriers();
        else if (group == "fallback")
            fallback();
        else if (group == "expiry")
            expiry();
        else if (group == "recovery")
            recovery(dir);
        else if (group == "native")
            native(dir, 0);
        else if (group == "outbox")
            native(dir, 1);
        else if (group == "corruption")
            corruption(dir);
        else if (group == "risk")
            risk();
        else if (group == "dirty")
            native(dir, 2);
        else if (group == "handoff")
            native(dir, 3);
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
