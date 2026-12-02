#include "research/forecast_publisher.hpp"
#include "research/forecast_study.hpp"
#include "research/journal.hpp"
#include "research/sha256.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
namespace {
using namespace research;
using namespace research::learning;
std::uint64_t checks{};
std::string executable;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
struct Fixture {
    Model model{};
    std::string artifact;
    PipelineConfig config{};
    Fixture() {
        std::vector<data::LabelRow> rows;
        for (std::size_t i = 0; i < study::train_seeds.size(); ++i) {
            auto t = study::generate(study::Family::persistent_signal, study::train_seeds[i],
                                     study::Cohort::train, i, 2048, {500000});
            rows.insert(rows.end(), t.rows.begin(), t.rows.end());
        }
        const auto m = fit(rows, study::configuration({500000}));
        CHECK(m);
        model = m.value;
        artifact = encode_model(model);
        config.forecast.horizon = model.config.labels.horizon;
        config.forecast.ttl = {1000000};
        config.order_latency = model.config.labels.latency;
        config.forecast.ambiguity = 0;
        config.forecast.variance = .000001;
        config.capital.enabled = true;
        config.capital.max_short = {50};
        config.target.cost_per_asset = 0;
        config.fee_per_asset = {10};
        config.published_forecast = {true,
                                     false,
                                     81,
                                     model.config.version,
                                     128,
                                     provenance::sha256(artifact),
                                     model.config.available,
                                     config.order_latency,
                                     model.config.tick};
    }
    Observation quote(std::uint64_t seq = 1, Time t = {21000000000}) const {
        return {
            {{1, 1, 1}, seq, t, t, Quality::valid, seq == 1}, {99999900}, {100000100}, {160}, {40}};
    }
    data::FeatureState feature() const {
        data::FeatureEngine fe({model.config.tick, config.forecast.ttl});
        auto r = fe.observe(quote(), quote().stamp.available);
        CHECK(r);
        return r.value;
    }
};
struct Driver {
    Fixture f;
    std::unique_ptr<SessionEngine> core;
    std::unique_ptr<ForecastPublisher> pub;
    data::FeatureEngine fe;
    std::uint64_t seq{};
    explicit Driver(bool reference = false, std::uint64_t support = 128)
        : fe({f.model.config.tick, f.config.forecast.ttl}) {
        f.config.published_forecast.allow_zero_reference = reference;
        f.config.published_forecast.minimum_support = support;
        core = std::make_unique<SessionEngine>(f.config);
        pub = std::make_unique<ForecastPublisher>(f.artifact, f.config);
        CHECK(core->valid_config());
        CHECK(pub->ready());
    }
    EventOutcome send(Event e) {
        e.sequence = ++seq;
        return core->apply(e);
    }
    EventOutcome market(Observation q) {
        Event e{};
        e.kind = EventKind::observation;
        e.available = q.stamp.available;
        e.observation = q;
        return send(e);
    }
    Event publication(Observation q) {
        auto x = fe.observe(q, q.stamp.available);
        CHECK(x);
        Event e{};
        e.kind = EventKind::forecast;
        e.available = {q.stamp.available.value + 10};
        e.forecast = pub->publish(x.value, e.available, core->sequence());
        return e;
    }
    EventOutcome start() {
        auto q = f.quote();
        CHECK(market(q).status == Status::ok);
        return send(publication(q));
    }
    EventOutcome timer(Time t) {
        Event e{};
        e.available = t;
        return send(e);
    }
    EventOutcome submit() {
        auto o = core->last_outcome();
        CHECK(o.suggested_delta.value > 0);
        Event e{};
        e.kind = EventKind::submit;
        e.available = core->now();
        e.order = {1, o.decision.id, {1, 1, 1}, Side::buy, {1}, e.available};
        return send(e);
    }
};
void publication() {
    Driver d;
    auto o = d.start();
    CHECK(o.status == Status::ok);
    CHECK(o.decision.id == 1);
    CHECK(o.forecast.origin == ForecastOrigin::learned && o.forecast_status == Status::ok);
    CHECK(o.decision.target.value > 0 && o.suggested_delta.value > 0);
    const auto p = d.pub->publish(d.f.feature(), d.core->now(), 1);
    CHECK(p == o.forecast);
    Forecast f{p.basis, p.available,    p.valid_until, p.horizon, p.mean, p.residual_second_moment,
               0,       p.model_version};
    auto tc = d.f.config.target;
    tc.limit = {4};
    tc.cost_per_asset = .00011;
    auto q = robust_target({0}, f, tc);
    CHECK(q);
    CHECK(q.value == o.decision.target);
    CHECK(p.q10 <= p.q50 && p.q50 <= p.q90);
}
void codec() {
    Driver d;
    auto q = d.f.quote();
    CHECK(d.market(q).status == Status::ok);
    auto e = d.publication(q);
    e.sequence = 2;
    auto wire = encode_event(e);
    CHECK(wire);
    CHECK(wire.value.size <= 256);
    auto decoded = decode_event(wire.value.view());
    CHECK(decoded);
    CHECK(decoded.value.forecast == e.forecast);
    for (std::size_t n = 0; n < wire.value.size; ++n)
        CHECK(!decode_event(wire.value.view().first(n)));
    auto bad = wire.value;
    bad.bytes[bad.size++] = std::byte{0};
    CHECK(!decode_event(bad.view()));
    bad = wire.value;
    bad.bytes[0] = std::byte{8};
    CHECK(decode_event(bad.view()).status == Status::incompatible);
    bad = wire.value;
    bad.bytes[bad.size - 3] = std::byte{255};
    CHECK(!decode_event(bad.view()));
    e.forecast.origin = static_cast<ForecastOrigin>(255);
    CHECK(!encode_event(e));
    auto cfg = encode_config(d.f.config);
    CHECK(cfg);
    CHECK(cfg.value.size <= 512);
    auto dc = decode_config(cfg.value.view());
    CHECK(dc);
    auto round = encode_config(dc.value);
    CHECK(round);
    CHECK(
        round.value.size == cfg.value.size &&
        std::equal(round.value.view().begin(), round.value.view().end(), cfg.value.view().begin()));
    for (std::size_t n = 0; n < cfg.value.size; ++n)
        CHECK(!decode_config(cfg.value.view().first(n)));
}
void causality() {
    Driver d;
    auto q = d.f.quote();
    auto wait = d.market(q);
    CHECK(wait.decision.id == 0);
    CHECK(!wait.permission.may_increase && !wait.permission.may_reduce);
    auto e = d.publication(q), bad = e;
    bad.forecast.based_on_event = 2;
    CHECK(d.send(bad).status == Status::incompatible);
    CHECK(d.core->last_outcome().decision.id == 0);
    CHECK(d.send(e).status == Status::ok);
    auto out = d.send(e);
    CHECK(out.status == Status::duplicate);
    CHECK(out.decision.id == 0 && !out.permission.may_increase);
    q = d.f.quote(2, {21000100000});
    CHECK(d.market(q).status == Status::ok);
    e = d.publication(q);
    CHECK(d.send(e).status == Status::ok);
    auto previous = d.core->last_outcome();
    e.sequence = d.seq;
    CHECK(d.core->apply(e).status == Status::duplicate);
    CHECK(d.core->sequence() == d.seq);
    CHECK(d.core->last_outcome().digest == previous.digest &&
          d.core->last_outcome().decision.id == previous.decision.id);
}
void fallback() {
    Driver d(true, 1000000);
    auto o = d.start();
    CHECK(o.status == Status::ok);
    CHECK(o.forecast.origin == ForecastOrigin::zero_reference &&
          o.forecast.reason == Status::unavailable);
    CHECK(o.forecast.mean == 0 && o.forecast.support == 0 && o.decision.target.value == 0);
    CHECK(o.forecast.residual_second_moment == d.f.config.forecast.variance);
    Driver a(false, 1000000);
    o = a.start();
    CHECK(o.status == Status::unavailable);
    CHECK(o.decision.id == 0);
    Fixture f;
    auto c = f.config;
    c.published_forecast.allow_zero_reference = true;
    ForecastPublisher pub(f.artifact, c);
    auto x = f.feature();
    x.ofi_event = {1000000};
    auto p = pub.publish(x, {21000000010}, 1);
    CHECK(p.origin == ForecastOrigin::zero_reference);
    x = f.feature();
    p = pub.publish(x, {21001000001}, 1);
    CHECK(p.origin == ForecastOrigin::absent && p.reason == Status::stale);
    x.quote.stamp.identity.instrument = 2;
    p = pub.publish(x, {21000000010}, 1);
    CHECK(p.origin == ForecastOrigin::absent);
    x = f.feature();
    p = pub.publish(x, {1}, 1);
    CHECK(p.origin == ForecastOrigin::absent);
    x.status = Status::gap;
    p = pub.publish(x, {21000000010}, 1);
    CHECK(p.origin == ForecastOrigin::absent);
}
void expiry() {
    Driver d;
    auto o = d.start();
    auto end = o.forecast.valid_until;
    CHECK(d.core->next_wakeup().value.value == end.value + 1);
    CHECK(d.timer(end).permission.may_increase);
    o = d.timer({end.value + 1});
    CHECK(!o.permission.may_increase && o.suggested_delta.value == 0);
    Driver delayed;
    auto q = delayed.f.quote();
    CHECK(delayed.market(q).status == Status::ok);
    auto e = delayed.publication(q);
    e.available = {q.stamp.available.value + 500000};
    e.forecast.available = e.available;
    o = delayed.send(e);
    CHECK(o.status == Status::ok);
    CHECK(o.forecast.valid_until.value == q.stamp.available.value + 1000000);
    CHECK(delayed.core->next_wakeup().value.value == q.stamp.available.value + 1000001);
}
void lifecycle() {
    Driver d;
    CHECK(d.start().status == Status::ok);
    CHECK(d.submit().status == Status::ok);
    CHECK(d.core->account().pending_buy.value == 1);
    CHECK(d.core->account().pending_buy_cash.value == 100000100);
    CHECK(d.core->transmission_status(1, d.core->now()) == Status::ok);
    CHECK(d.core->transmission_deadline(1).value == d.core->last_outcome().forecast.valid_until);
    auto q = d.f.quote(2, {21000100000});
    auto o = d.market(q);
    CHECK(o.generated_cancels == 1 && o.unresolved_cancels == 1 && o.decision.id == 0);
    CHECK(d.send(d.publication(q)).status == Status::ok);
    CHECK(!d.core->last_outcome().permission.may_increase);
    Event e{};
    e.kind = EventKind::fill;
    e.available = d.core->now();
    e.fill = {1, 1, {1, 1, 1}, {1}, {100000100}, {10}, e.available, e.available};
    o = d.send(e);
    CHECK(o.status == Status::ok && o.account.position.value == 1 &&
          o.account.pending_buy.value == 0);
    CHECK(o.account.cash.value == d.f.config.initial_cash.value - 100000110);
    q = d.f.quote(3, {21000200000});
    CHECK(d.market(q).decision.id == 0);
    e = d.publication(q);
    e.forecast.model_sha256[0] ^= 1;
    o = d.send(e);
    CHECK(o.status == Status::incompatible && !o.permission.may_increase);
}
void guards() {
    Fixture f;
    auto c = f.config;
    c.order_latency.value++;
    auto core = std::make_unique<SessionEngine>(c);
    CHECK(!core->valid_config());
    CHECK(!ForecastPublisher(f.artifact, c).ready());
    c = f.config;
    c.native_control.required = true;
    core = std::make_unique<SessionEngine>(c);
    CHECK(!core->valid_config());
    c = f.config;
    c.tracking.mode = Mode::parent_execution;
    CHECK(!ForecastPublisher(f.artifact, c).ready());
    CHECK(!ForecastPublisher(f.artifact + "x", f.config).ready());
    c = f.config;
    c.published_forecast.model_sha256[2] ^= 1;
    CHECK(!ForecastPublisher(f.artifact, c).ready());
    Pipeline old(f.config);
    CHECK(old.terminal_fault() == Status::unsupported);
    for (int k = 0; k < 10; ++k) {
        Driver d;
        auto q = d.f.quote();
        CHECK(d.market(q).status == Status::ok);
        auto e = d.publication(q);
        switch (k) {
        case 0:
            e.forecast.source++;
            break;
        case 1:
            e.forecast.model_version++;
            break;
        case 2:
            e.forecast.latency.value++;
            break;
        case 3:
            e.forecast.horizon.value++;
            break;
        case 4:
            e.forecast.basis.sequence++;
            break;
        case 5:
            e.forecast.mean = std::numeric_limits<double>::quiet_NaN();
            break;
        case 6:
            e.forecast.residual_second_moment = -1;
            break;
        case 7:
            e.forecast.q10 = e.forecast.q90 + 1;
            break;
        case 8:
            e.forecast.valid_until.value++;
            break;
        default:
            e.forecast.support = 1;
            break;
        }
        auto o = d.send(e);
        CHECK(o.status != Status::ok && o.decision.id == 0 && !o.permission.may_increase);
    }
}
std::string bytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
void cold(const std::filesystem::path& p, std::uint64_t digest) {
    auto j = DurableSession::open(p);
    CHECK(j->engine().sequence() == 3 && j->engine().digest() == digest);
    CHECK(j->engine().account().pending_buy.value == 1);
    CHECK(j->engine().last_outcome().forecast.origin == ForecastOrigin::learned);
}
void recovery() {
    Fixture f;
    auto dir = std::filesystem::temp_directory_path() /
               ("rp-forecast-recovery-" + std::to_string(static_cast<long long>(::getpid())));
    CHECK(std::filesystem::create_directory(dir));
    auto a = DurableSession::create(dir / "full.wal", f.config);
    auto b = DurableSession::create(dir / "resumed.wal", f.config);
    ForecastPublisher pub(f.artifact, f.config);
    Event e{};
    auto q = f.quote();
    e.kind = EventKind::observation;
    e.sequence = 1;
    e.available = q.stamp.available;
    e.observation = q;
    CHECK(a->append(e).committed && b->append(e).committed);
    e = {};
    e.sequence = 2;
    e.kind = EventKind::forecast;
    e.available = {q.stamp.available.value + 10};
    e.forecast = pub.publish(f.feature(), e.available, 1);
    CHECK(a->append(e).outcome.status == Status::ok && b->append(e).committed);
    e = {};
    e.sequence = 3;
    e.kind = EventKind::submit;
    e.available = a->engine().now();
    e.order = {1, 1, {1, 1, 1}, Side::buy, {1}, e.available};
    CHECK(a->append(e).outcome.status == Status::ok && b->append(e).committed);
    auto digest = a->engine().digest();
    b.reset();
    auto child = ::fork();
    CHECK(child >= 0);
    if (child == 0) {
        auto n = std::to_string(digest), p = (dir / "resumed.wal").string();
        ::execl(executable.c_str(), executable.c_str(), "cold", p.c_str(), n.c_str(), nullptr);
        ::_exit(127);
    }
    int status{};
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    b = DurableSession::open(dir / "resumed.wal");
    e = {};
    e.sequence = 4;
    e.available = {q.stamp.available.value + 1000001};
    auto x = a->append(e), y = b->append(e);
    CHECK(x.outcome.generated_cancels == 1 && x.outcome.digest == y.outcome.digest);
    e = {};
    e.sequence = 5;
    e.kind = EventKind::fill;
    e.available = a->engine().now();
    e.fill = {1, 1, {1, 1, 1}, {1}, {100000100}, {10}, e.available, e.available};
    x = a->append(e);
    y = b->append(e);
    CHECK(x.outcome.status == Status::ok && x.outcome.account.position.value == 1);
    CHECK(x.outcome.digest == y.outcome.digest);
    a.reset();
    b.reset();
    CHECK(bytes(dir / "full.wal") == bytes(dir / "resumed.wal"));
    std::filesystem::remove_all(dir);
}
void scenario(const std::filesystem::path& dir) {
    CHECK(std::filesystem::create_directory(dir));
    Fixture f;
    std::ofstream model(dir / "model.txt");
    model << f.artifact;
    model.close();
    auto journal = DurableSession::create(dir / "learned.wal", f.config);
    ForecastPublisher pub(f.artifact, f.config);
    data::FeatureEngine fe({f.model.config.tick, f.config.forecast.ttl});
    std::ofstream csv(dir / "decisions.csv");
    csv << std::setprecision(17);
    csv << "quote_sequence,available,bid,ask,bid_size,ask_size,imbalance,spread_"
           "ticks,ofi,depth,mean,residual_second_moment,q10,q50,q90,target,"
           "suggested,origin,digest\n";
    auto trajectory = study::generate(study::Family::persistent_signal, study::validation_seeds[0],
                                      study::Cohort::validation, 0, 1024, {500000});
    std::uint64_t seq{};
    for (auto q : trajectory.quotes) {
        q.stamp.identity = f.config.identity;
        Event e{};
        e.sequence = ++seq;
        e.kind = EventKind::observation;
        e.available = q.stamp.available;
        e.observation = q;
        CHECK(journal->append(e).outcome.status == Status::ok);
        auto feature = fe.observe(q, q.stamp.available);
        CHECK(feature);
        e = {};
        e.sequence = ++seq;
        e.kind = EventKind::forecast;
        e.available = {q.stamp.available.value + 10};
        e.forecast = pub.publish(feature.value, e.available, seq - 1);
        auto out = journal->append(e);
        CHECK(out.committed && out.outcome.status == Status::ok);
        auto p = out.outcome.forecast;
        auto v = data::feature_vector(feature.value);
        CHECK(v);
        csv << q.stamp.sequence << ',' << q.stamp.available.value << ',' << q.bid.value << ','
            << q.ask.value << ',' << q.bid_size.value << ',' << q.ask_size.value << ','
            << v.value[0] << ',' << v.value[1] << ',' << v.value[2] << ',' << v.value[3] << ','
            << p.mean << ',' << p.residual_second_moment << ',' << p.q10 << ',' << p.q50 << ','
            << p.q90 << ',' << out.outcome.decision.target.value << ','
            << out.outcome.suggested_delta.value << ',' << static_cast<unsigned>(p.origin) << ','
            << out.outcome.digest << '\n';
    }
    std::ofstream report(dir / "report.json");
    report << "{\"observations\":1024,\"events\":" << seq << ",\"model_sha256\":\""
           << provenance::hex(f.config.published_forecast.model_sha256)
           << "\",\"digest\":" << journal->engine().digest()
           << ",\"trades\":0,\"market_qualification\":false}\n";
}
} // namespace
int main(int argc, char** argv) {
    try {
        executable = std::filesystem::absolute(argv[0]).string();
        std::string g = argc > 1 ? argv[1] : "";
        if (g == "publication")
            publication();
        else if (g == "codec")
            codec();
        else if (g == "causality")
            causality();
        else if (g == "fallback")
            fallback();
        else if (g == "expiry")
            expiry();
        else if (g == "lifecycle")
            lifecycle();
        else if (g == "guards")
            guards();
        else if (g == "recovery")
            recovery();
        else if (g == "cold" && argc == 4)
            cold(argv[2], std::stoull(argv[3]));
        else if (g == "scenario" && argc == 3)
            scenario(argv[2]);
        else
            throw std::runtime_error("unknown group");
        std::cout << "{\"group\":\"" << g << "\",\"checks\":" << checks << "}\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
