#include "../scenarios/risk_runtime_fixture.hpp"
#include "research/source_journal.hpp"
#include "research/unit_transform.hpp"
#include <fstream>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
using namespace research::qualification;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void config() {
    auto c = risk_config();
    auto engine = std::make_unique<SessionEngine>(c);
    CHECK(engine->valid_config());
    Pipeline old(c);
    CHECK(old.terminal_fault() == Status::unsupported);
    for (unsigned n = 0; n < 7; ++n) {
        auto bad = c;
        switch (n) {
        case 0:
            bad.risk_control.source = 0;
            break;
        case 1:
            bad.tracking.mode = Mode::parent_execution;
            break;
        case 2:
            bad.epoch_source = 1;
            break;
        case 3:
            bad.quantity_step = {2};
            break;
        case 4:
            bad.capital.enabled = false;
            break;
        case 5:
            bad.cost_runtime = {};
            break;
        default:
            bad.decision_policy = {DecisionVariant::fixed_sign, {8}, 8};
            break;
        }
        CHECK(!encode_config(bad));
        auto e = std::make_unique<SessionEngine>(bad);
        CHECK(!e->valid_config());
    }
}
void codec() {
    auto c = risk_config();
    auto b = encode_config(c);
    CHECK(b && b.value.size == 639 && b.value.bytes[0] == std::byte{15});
    auto d = decode_config(b.value.view());
    CHECK(d && d.value.risk_control.budget == c.risk_control.budget &&
          encode_config(d.value).value.bytes == b.value.bytes);
    for (std::size_t n = 0; n < b.value.size; ++n)
        CHECK(!decode_config(b.value.view().first(n)));
    RiskDriver a;
    a.market(Status::unavailable);
    Event e{};
    e.kind = EventKind::risk_update;
    e.sequence = 1;
    e.available = {1001};
    e.risk_update = risk_publication(c, a.quote, 0, {1001});
    auto w = encode_event(e);
    CHECK(w && w.value.size == 205 && w.value.bytes[0] == std::byte{11});
    auto x = decode_event(w.value.view());
    CHECK(x && x.value == e);
    for (std::size_t n = 0; n < w.value.size; ++n)
        CHECK(!decode_event(w.value.view().first(n)));
    w.value.bytes[0] = std::byte{9};
    CHECK(!decode_event(w.value.view()));
    SourceInput i{};
    i.kind = SourceKind::action;
    i.action = e;
    i.available = e.available;
    auto sb = encode_source_input(i);
    e.sequence = 0; // source records assign the account sequence during replay
    CHECK(sb && decode_source_input(sb.value.view()).value.action == e);
    c.risk_control = {};
    CHECK(encode_config(c).value.size == 474);
}
void flow() {
    RiskDriver d;
    auto o = d.market(Status::unavailable);
    CHECK(o.suggested_delta.value == 0 && o.risk_status == Status::unavailable);
    o = d.update();
    CHECK(o.risk_version == 1 && o.decision.target.value == 2 && o.suggested_delta.value == 2);
    o = d.submit(1, 2);
    CHECK(o.account.pending_buy.value == 2 && o.risk_capacity_used.value == 2);
    CHECK(d.core().transmission_status(1, {d.time}) == Status::ok);
    o = d.update({0});
    CHECK(o.risk_version == 2 && o.generated_cancels == 1 && o.account.pending_buy.value == 2 &&
          o.suggested_delta.value == 0);
    CHECK(d.core().transmission_status(1, {d.time}) != Status::ok);
}
void causality() {
    for (unsigned kind = 0; kind < 7; ++kind) {
        RiskDriver d;
        d.market(Status::unavailable);
        d.update();
        Event e{};
        e.kind = EventKind::risk_update;
        e.risk_update = risk_publication(d.config, d.quote, 1, {d.time + 1});
        Status expect = Status::invalid;
        switch (kind) {
        case 0:
            e.risk_update.source++;
            expect = Status::incompatible;
            break;
        case 1:
            e.risk_update.expected_version = 0;
            expect = Status::conflict;
            break;
        case 2:
            e.risk_update.inputs.available.value++;
            expect = Status::future;
            break;
        case 3:
            e.risk_update.inputs.valid_until = {1};
            expect = Status::invalid;
            break;
        case 4:
            e.risk_update.inputs.basis.identity.generation++;
            expect = Status::incompatible;
            break;
        case 5:
            e.risk_update.provenance.fill(0);
            break;
        default:
            e.risk_update.inputs.source = 0;
            break;
        }
        auto o = d.emit(e, expect);
        CHECK(o.risk_version == 1 && o.risk_status == Status::unavailable &&
              o.suggested_delta.value == 0);
        Event t{};
        t.kind = EventKind::timer;
        o = d.emit(t);
        CHECK(o.risk_status == Status::unavailable);
        o = d.update();
        CHECK(o.risk_version == 2 && o.risk_status == Status::ok);
    }
}
void duplicate() {
    RiskDriver d;
    d.market(Status::unavailable);
    d.update();
    auto original = d.last;
    Event e = original;
    e.sequence = 0;
    auto o = d.emit(e, Status::duplicate);
    CHECK(o.risk_version == 1);
    e.risk_update.inputs.market_volume.value++;
    o = d.emit(e, Status::conflict);
    CHECK(o.risk_status == Status::unavailable && o.risk_version == 1);
    o = d.emit(original, Status::duplicate);
    CHECK(o.risk_status == Status::unavailable);
    CHECK(d.update().risk_status == Status::ok);
}
void deadlines() {
    RiskDriver d;
    d.market(Status::unavailable);
    auto o = d.update();
    const auto expiry = o.risk_valid_until;
    d.submit(1, 2);
    CHECK(d.core().transmission_deadline(1).value.value <= expiry.value);
    d.time = expiry.value;
    Event e{};
    e.kind = EventKind::timer;
    o = d.emit(e);
    CHECK(o.risk_status == Status::stale && o.account.pending_buy.value == 2 &&
          o.generated_cancels == 1);
    CHECK(d.core().transmission_status(1, {d.time}) != Status::ok);
}
void fills() {
    RiskDriver d;
    d.market(Status::unavailable);
    d.update();
    d.submit(1, 2);
    const auto sent = d.time;
    auto o = d.update({0});
    auto cancel = o.cancel_id;
    CHECK(cancel);
    o = d.fact(EventKind::cancel_accepted, cancel, {d.time});
    CHECK(o.account.pending_buy.value == 2 && o.generated_cancels == 0 &&
          o.unresolved_cancels == 0 && d.core().order(1)->state == OrderState::cancel_pending);
    Event e{};
    e.kind = EventKind::fill;
    e.fill = {1, 1, d.config.identity, {1}, d.quote.ask, {100}, {sent}, {d.time + 1}};
    o = d.emit(e);
    CHECK(o.status == Status::ok && o.account.position.value == 1 &&
          o.account.pending_buy.value == 1 && o.risk_capacity_used.value == 2);
    e = {};
    e.kind = EventKind::order_closure;
    e.closure = {1, 9, 1, d.config.identity, {1}, {d.time}, {d.time + 1}};
    o = d.emit(e);
    CHECK(o.account.pending_buy.value == 0);
    e = {};
    e.kind = EventKind::fill;
    e.fill = {2, 1, d.config.identity, {1}, d.quote.ask, {100}, {sent}, {d.time + 1}};
    o = d.emit(e);
    CHECK(o.account.position.value == 2 && o.account.fees.value == 200 &&
          o.risk_capacity_used.value == 2);
}
void reductions() {
    RiskDriver d;
    d.market(Status::unavailable);
    d.update();
    d.submit(1, 2);
    auto sent = d.time;
    Event f{};
    f.kind = EventKind::fill;
    f.fill = {1, 1, d.config.identity, {2}, d.quote.ask, {200}, {sent}, {d.time + 1}};
    d.emit(f);
    Event u{};
    u.kind = EventKind::risk_update;
    u.risk_update = risk_publication(d.config, d.quote, 1, {d.time + 1});
    u.risk_update.inputs.sigma_h = {2000000};
    auto o = d.emit(u);
    CHECK(o.decision.target.value == 1 && o.suggested_delta.value == -1);
    o = d.submit(2, -1);
    CHECK(o.account.pending_sell.value == 1);
}
void quota() {
    auto c = risk_config();
    c.risk_control.budget.input_ttl = {1000000000};
    RiskDriver d(c);
    d.market(Status::unavailable);
    d.update();
    d.submit(1, 2);
    Event f{};
    f.kind = EventKind::fill;
    f.fill = {1, 1, c.identity, {2}, d.quote.ask, {200}, {d.time}, {d.time + 1}};
    d.emit(f);
    const auto terminal = d.time;
    d.time = terminal + c.risk_control.budget.liquidation_horizon.value - 1;
    CHECK(d.fact(EventKind::timer, 0).risk_capacity_used.value == 2); // inclusive
    CHECK(d.fact(EventKind::timer, 0).risk_capacity_used.value == 0);
}
void facts() {
    RiskDriver d;
    d.market(Status::unavailable);
    d.update();
    d.submit(1, 2);
    const auto cancel = d.update({0}).cancel_id;
    const auto ack = d.time + 1;
    d.fact(EventKind::cancel_accepted, cancel, {ack});
    Event f{};
    f.kind = EventKind::fill;
    f.fill = {1, 1, d.config.identity, {1}, d.quote.ask, {100}, {ack + 1}, {d.time + 1}};
    const auto o = d.emit(f); // book authoritative fact, then stop on contradiction
    CHECK(o.account.position.value == 1 && o.account.fees.value == 100);
    CHECK(o.permission.reason == Status::conflict && !o.permission.may_reduce);
    CHECK(o.account.pending_buy.value == 1 && o.risk_capacity_used.value == 2);
    CHECK(o.generated_cancels == 0);
}
void learned() {
    auto c = risk_config();
    c.published_forecast = {true, false, 81, 1, 128, {}, {0}, c.order_latency, {1}};
    c.published_forecast.model_sha256[0] = 1;
    RiskDriver d(c);
    d.market();
    CHECK(d.update().decision.id == 0); // risk publication never invents alpha
    Event e{};
    e.kind = EventKind::forecast;
    e.forecast = {81,
                  1,
                  1,
                  200,
                  c.published_forecast.model_sha256,
                  d.quote.stamp,
                  {d.time + 1},
                  {d.time + 100},
                  c.order_latency,
                  c.forecast.horizon,
                  .12,
                  .000002,
                  -.1,
                  0,
                  .2,
                  ForecastOrigin::learned,
                  Status::ok,
                  false};
    auto o = d.emit(e);
    CHECK(o.decision.id && o.decision.target.value == 2 && o.suggested_delta.value == 2);
    o = d.update();
    CHECK(o.decision.id && o.forecast_status == Status::ok);
    e.forecast.available = {d.time + 1};
    e.forecast.source++;
    o = d.emit(e, Status::incompatible);
    CHECK(o.decision.id == 0);
    CHECK(d.update().decision.id == 0); // no resurrection after rejected forecast
    d.market();
    CHECK(d.update().decision.id == 0); // new quote requires a fresh learned publication
}
void recovery(const std::filesystem::path& base, const char* app) {
    auto dir = base / ("risk-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    auto p = dir / "account";
    std::uint64_t digest{};
    {
        RiskDriver d(risk_config(), p);
        d.market(Status::unavailable);
        d.update();
        d.submit(1, 2);
        d.update({0});
        digest = d.core().digest();
    }
    auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(app, app, "read", p.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    auto d = DurableSession::open(p);
    CHECK(d->engine().digest() == digest && d->engine().account().pending_buy.value == 2 &&
          d->engine().last_outcome().risk_version == 2);
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string g = argc > 1 ? argv[1] : "";
        if (g == "config")
            config();
        else if (g == "codec")
            codec();
        else if (g == "flow")
            flow();
        else if (g == "causality")
            causality();
        else if (g == "duplicate")
            duplicate();
        else if (g == "deadlines")
            deadlines();
        else if (g == "fills")
            fills();
        else if (g == "reductions")
            reductions();
        else if (g == "quota")
            quota();
        else if (g == "facts")
            facts();
        else if (g == "learned")
            learned();
        else if (g == "recovery" && argc == 3)
            recovery(argv[2], argv[0]);
        else if (g == "read" && argc == 3) {
            auto s = DurableSession::open(argv[2]);
            CHECK(s->engine().last_outcome().risk_version == 2 &&
                  s->engine().account().pending_buy.value == 2);
        } else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
