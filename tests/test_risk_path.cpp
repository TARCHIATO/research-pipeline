#include "../scenarios/path_fixture.hpp"
#include <iostream>
#include <vector>
using namespace research;
using namespace research::qualification;
namespace rp = research::risk_path;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
struct Fixture {
    std::unique_ptr<PathFixture> f;
    std::unique_ptr<rp::Workspace> w{std::make_unique<rp::Workspace>()};
    std::array<rp::Row, 512> trace{};
    explicit Fixture(PathCase c = {}) : f(std::make_unique<PathFixture>(c)) {}
    rp::Summary run() {
        return rp::run(f->config, f->seed.input, f->seed.ledger, f->path(), *w, trace);
    }
};
void execution() {
    for (auto sign : {-1, 1}) {
        PathCase c{};
        c.sign = sign;
        Fixture f(c);
        const auto before = f.f->seed.ledger.account();
        auto s = f.run();
        CHECK(s.status == Status::ok && s.orders > 0 && s.orders == s.fills && s.flat_completed &&
              !s.position.value && !s.pending_buy.value && !s.pending_sell.value);
        CHECK(f.w->ledger.order(2) && f.w->ledger.order(2)->state == OrderState::filled);
        CHECK(f.w->ledger.account().fill_count == before.fill_count + s.fills);
        CHECK(f.f->seed.ledger.account().position == before.position &&
              f.f->seed.ledger.account().cash == before.cash);
        CHECK(s.flat_at.value >= 260 && s.flat_at.value <= 400 && !s.trace_truncated);
    }
}
void quota() {
    PathCase c{};
    c.reference = 8;
    c.family = 2;
    Fixture f(c);
    auto s = f.run();
    CHECK(s.status == Status::ok && s.flat_completed);
    std::vector<rp::Row> orders;
    for (unsigned i = 0; i < s.rows; ++i)
        if (f.trace[i].kind == rp::Kind::submit) {
            const auto& r = f.trace[i];
            CHECK(r.at.value >= 140 && r.quota.value <= (r.at.value < 240 ? 1 : 8) &&
                  r.gate_status == Status::ok);
            if (r.at.value < 240)
                orders.push_back(r);
        }
    CHECK(orders.size() == 7);
    for (std::size_t i = 1; i < orders.size(); ++i)
        CHECK(orders[i].at.value >= orders[i - 1].at.value + c.latency + 11);
    CHECK(s.breach_time.value > 0 && s.excess_area.lo > 0);
}
void venue() {
    PathCase c{};
    c.family = 5;
    Fixture f(c);
    auto s = f.run();
    CHECK(s.status == Status::ok && s.flat_completed);
    bool first = true;
    for (unsigned i = 0; i < s.rows; ++i)
        if (f.trace[i].kind == rp::Kind::fill && first) {
            CHECK(f.trace[i].at.value == 222);
            first = false;
        }
    CHECK(!first && s.scenario_breach_time.value > 0);
    CHECK(f.trace[2].at.value <= 147); // data/submit exist before delayed fills
}
void causality() {
    Fixture a, b;
    b.f->nodes[3].venue_volume = {0};
    b.f->nodes[4].venue_volume = {0};
    auto sa = a.run(), sb = b.run();
    CHECK(sa.status == Status::ok && sb.status == Status::ok);
    unsigned i{};
    for (; i < sa.rows && a.trace[i].at.value < 160; ++i) {
        const auto& x = a.trace[i];
        const auto& y = b.trace[i];
        CHECK(x.at == y.at && x.kind == y.kind && x.cash == y.cash && x.position == y.position &&
              x.target == y.target);
    }
    CHECK(i > 0);
    PathCase c{};
    c.model_delay = 7;
    Fixture lag(c);
    auto sl = lag.run();
    CHECK(sl.status == Status::ok);
    for (unsigned j = 0; j < sl.rows; ++j)
        if (lag.trace[j].kind == rp::Kind::submit)
            CHECK(lag.trace[j].at.value >= 147);
}
void finance() {
    for (auto sign : {-1, 1})
        for (unsigned family : {0U, 3U, 4U})
            for (auto drift : {-1, 1}) {
                PathCase c{};
                c.sign = sign;
                c.family = family;
                c.drift = drift;
                Fixture f(c);
                auto s = f.run();
                CHECK(s.status == Status::ok && s.flat_completed);
                CHECK(s.final_equity.value - s.initial_equity.value ==
                      s.price_pnl.value - s.execution_cost.value);
                CHECK(s.execution_cost.value >= s.fills * 100 &&
                      s.fees.value == c.reference * 100 + s.fills * 100);
                CHECK(s.final_equity == s.cash && s.maximum_drawdown.value >= 0 &&
                      !s.exposure_area.hi && !s.risk_area.hi);
            }
}
void censor() {
    PathCase c{};
    c.family = 1;
    Fixture f(c);
    auto s = f.run();
    CHECK(s.status == Status::ok && !s.flat_completed && !s.flat_at.value);
    CHECK(s.orders == 1 && !s.fills && s.position.value == 2 && s.pending_sell.value == 1 &&
          s.execution_cost.value == 0);
    CHECK(f.w->ledger.order(2)->state == OrderState::accepted);
    c.family = 0;
    c.reference = 8;
    Fixture g(c);
    g.f->config.end = {265};
    auto t = g.run();
    CHECK(t.status == Status::ok && !t.flat_completed && t.position.value > 0);
}
void guards() {
    Fixture f;
    f.f->nodes[1].at = f.f->nodes[0].at;
    CHECK(f.run().status == Status::invalid);
    Fixture g;
    g.f->nodes[1].venue_volume = {-1};
    CHECK(g.run().status == Status::invalid);
    Fixture h;
    h.f->config.sign = 0;
    CHECK(h.run().status == Status::invalid);
    Fixture j;
    j.f->seed.input.order_latency = {0};
    CHECK(j.run().status == Status::invalid);
    PathCase borrowed{};
    borrowed.sign = -1;
    borrowed.family = 3;
    Fixture broker(borrowed);
    broker.f->seed.input.broker.max_short = {2};
    auto sb = broker.run();
    CHECK(sb.status == Status::ok && sb.flat_completed);
    for (unsigned i = 0; i < sb.rows; ++i)
        if (broker.trace[i].kind == rp::Kind::submit)
            CHECK(broker.trace[i].at.value >= 260);
    Fixture native;
    native.f->seed.input.native_interval = {1};
    CHECK(native.run().status == Status::unsupported);
    native.f->seed.input.native_interval = {};
    native.f->seed.input.native_not_before = {101};
    CHECK(native.run().status == Status::unsupported);
    Fixture k;
    for (std::size_t i = 1; i < k.f->count; ++i)
        k.f->nodes[i].inputs.sigma_h = {0};
    auto s = k.run();
    CHECK(s.status == Status::ok && s.unavailable_time.value == 260 && !s.orders &&
          !s.flat_completed);
}
void bounded() {
    Fixture f;
    f.f->config.max_orders = 1;
    auto s = f.run();
    CHECK(s.status == Status::capacity && s.orders == 1 && !s.flat_completed);
    PathCase large{};
    large.reference = 8;
    large.family = 1;
    Fixture wide(large);
    wide.f->config.end = {UINT64_MAX};
    auto sw = wide.run();
    CHECK(sw.status == Status::ok && !sw.flat_completed && sw.exposure_area.hi == 7 &&
          sw.exposure_area.lo == UINT64_MAX - 807);
    Fixture g;
    std::array<rp::Row, 1> one{};
    auto a = g.run();
    auto b = rp::run(g.f->config, g.f->seed.input, g.f->seed.ledger, g.f->path(), *g.w, one);
    CHECK(b.status == Status::ok && b.trace_truncated && b.rows == a.rows && b.cash == a.cash);
}
void matrix() {
    auto w = std::make_unique<rp::Workspace>();
    std::uint64_t n{};
    for_each_path([&](const PathCase& c) {
        auto f = std::make_unique<PathFixture>(c);
        for (unsigned policy = 0; policy < 3; ++policy) {
            f->config.policy = static_cast<risk_shock::Policy>(policy);
            auto s = rp::run(f->config, f->seed.input, f->seed.ledger, f->path(), *w);
            CHECK(s.status == Status::ok && s.end.value == 400 &&
                  s.initial_equity.value == 2000000000 - c.reference * 110);
            CHECK(s.final_equity.value - s.initial_equity.value ==
                  s.price_pnl.value - s.execution_cost.value);
            CHECK(s.fills <= s.orders && s.orders <= s.fills + 1 && s.breach_time.value <= 300 &&
                  s.scenario_breach_time.value <= 300);
            CHECK(s.fees.value == c.reference * 100 + s.fills * 100 && s.turnover.value == s.fills);
            CHECK(!s.flat_completed ||
                  (!s.position.value && !s.pending_buy.value && !s.pending_sell.value));
            CHECK(f->seed.ledger.account().position.value == c.sign * c.reference);
            ++n;
        }
    });
    CHECK(n == path_case_count * 3);
}
} // namespace
int main(int argc, char** argv) {
    try {
        const std::string g = argc == 2 ? argv[1] : "";
        if (g == "execution")
            execution();
        else if (g == "quota")
            quota();
        else if (g == "venue")
            venue();
        else if (g == "causality")
            causality();
        else if (g == "finance")
            finance();
        else if (g == "censor")
            censor();
        else if (g == "guards")
            guards();
        else if (g == "bounded")
            bounded();
        else if (g == "matrix")
            matrix();
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
