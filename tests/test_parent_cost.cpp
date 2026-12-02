#include "research/journal.hpp"
#include "research/parent_cost.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>
namespace {
using namespace research;
std::uint64_t checks{};
std::string executable;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
PipelineConfig config() {
    PipelineConfig c{};
    c.initial_cash = {1000 * money_scale};
    c.tracking.mode = Mode::parent_execution;
    c.tracking.max_child = {4};
    c.parent.source = 8;
    c.capital.enabled = true;
    c.capital.max_short = {20};
    c.accounting = {7, 8, 9};
    c.fee_per_asset = {10};
    c.cost_runtime = {
        true, 901, 1, {0}, {3000000000ULL}, {0}, {.03, .04, 100, 100, .005, .003, {10}}};
    return c;
}
Observation quote(std::uint64_t n = 1, Time t = {1000}) {
    return {{{1, 1, 1}, n, t, t, Quality::valid, n == 1},
            {100 * money_scale},
            {100 * money_scale},
            {1000},
            {1000}};
}
struct Driver {
    std::unique_ptr<SessionEngine> core;
    std::uint64_t seq{}, clock{999}, market_seq{};
    explicit Driver(PipelineConfig c = config()) : core(std::make_unique<SessionEngine>(c)) {
        CHECK(core->valid_config());
    }
    EventOutcome send(Event e) {
        e.sequence = ++seq;
        e.available = {++clock};
        return core->apply(e);
    }
    EventOutcome market(bool full = false) {
        Event e{};
        e.kind = EventKind::observation;
        e.observation = quote(++market_seq, {clock + 1});
        if (full)
            e.observation.stamp.full_snapshot = true;
        return send(e);
    }
    EventOutcome parent(Side side = Side::buy, std::int64_t quantity = 6) {
        Event e{};
        e.kind = EventKind::parent_start;
        e.parent = {1, 8, {1, 1, 1}, side, {quantity}, {2000000000ULL}, true};
        return send(e);
    }
    EventOutcome submit(std::uint64_t id = 1, std::int64_t qty = 4, Side side = Side::buy) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {id, core->last_outcome().decision.id, {1, 1, 1}, side, {qty}, {clock + 1}, 1};
        return send(e);
    }
    EventOutcome response(EventKind kind, std::uint64_t ref, Time exchange = {}) {
        Event e{};
        e.kind = kind;
        e.reference = ref;
        e.exchange = exchange.value ? exchange : Time{clock + 1};
        return send(e);
    }
    EventOutcome fill(std::uint64_t id, std::int64_t qty, Time exchange = {}) {
        Event e{};
        e.kind = EventKind::fill;
        e.fill = {id,
                  1,
                  {1, 1, 1},
                  {qty},
                  {100 * money_scale},
                  {qty * 10},
                  exchange.value ? exchange : Time{clock + 1},
                  {clock + 1}};
        return send(e);
    }
};
void codec() {
    auto c = config();
    auto w = encode_config(c);
    CHECK(w && w.value.size == 474 && w.value.bytes[0] == std::byte{11});
    auto d = decode_config(w.value.view());
    CHECK(d && d.value.cost_runtime.horizon.value == 0 &&
          d.value.tracking.mode == Mode::parent_execution);
    CHECK(encode_config(d.value).value.bytes == w.value.bytes);
    for (std::size_t n = 0; n < w.value.size; ++n)
        CHECK(!decode_config(w.value.view().first(n)));
    auto bad = w.value;
    bad.bytes[0] = std::byte{10};
    CHECK(!decode_config(bad.view()));
    c.tracking.mode = Mode::directional;
    CHECK(!encode_config(c));
    c = config();
    c.cost_runtime.horizon = {1};
    CHECK(!encode_config(c));
    c = config();
    c.cost_runtime = {};
    auto old = encode_config(c);
    CHECK(old && old.value.bytes[0] == std::byte{9});
    c = config();
    c.cost_runtime.model.fee_per_asset = {11};
    CHECK(!encode_config(c));
}
void projection() {
    ParentView p{};
    p.mandate = {1, 8, {1, 1, 1}, Side::sell, {6}, {2000000000}, true};
    p.phase = ParentPhase::active;
    p.remaining = p.available = {6};
    Account a{};
    a.position = {2};
    const auto cfg = config().cost_runtime;
    auto s = project_parent_costs(p, a, quote(), {1000000000}, cfg);
    CHECK(s.status == Status::ok && s.horizon.value == 1000000000 && s.terminal.value == -4);
    CHECK(std::abs(s.projected.entry - 6 * .04001) < 1e-14 &&
          std::abs(s.projected.readjustment - .03) < 1e-14);
    CHECK(s.projected.exit == 0 && std::abs(s.projected.borrow - .012) < 1e-14);
    p.live = {2};
    p.escrow = {1};
    p.available = {3};
    s = project_parent_costs(p, a, quote(), {1500000000}, cfg);
    CHECK(s.status == Status::ok && s.live.value == 2 && s.escrow.value == 1 &&
          s.remaining.value == 6);
    CHECK(std::abs(s.projected.borrow - .006) < 1e-14);
    p.available = {4};
    CHECK(project_parent_costs(p, a, quote(), {1500000000}, cfg).status == Status::invalid);
    p.available = {3};
    CHECK(project_parent_costs(p, a, quote(), {2000000000}, cfg).status == Status::stale);
    auto huge = cfg;
    huge.model.readjustment = 1e308;
    CHECK(project_parent_costs(p, a, quote(), {1000}, huge).status == Status::overflow);
    p.phase = ParentPhase::completed;
    CHECK(project_parent_costs(p, a, quote(), {1000}, cfg).status == Status::wrong_state);
}
void flow() {
    Driver d;
    CHECK(d.market().parent_cost.status == Status::wrong_state);
    auto o = d.parent();
    CHECK(o.status == Status::ok && o.parent_cost.status == Status::ok);
    CHECK(o.decision.target.value == 6 && o.parent_cost.remaining.value == 6 &&
          o.parent_cost.projected.exit == 0);
    CHECK(d.submit().parent_cost.live.value == 4);
    o = d.fill(1, 2);
    CHECK(o.status == Status::ok && o.parent_cost.executed.value == 2 &&
          o.parent_cost.remaining.value == 4 && o.parent_cost.live.value == 2);
    CHECK(std::abs(o.parent_cost.projected.entry - 4 * .03001) < 1e-14 &&
          o.account.fees.value == 20 && o.account.financing.value == 0);
    auto expensive = config();
    expensive.cost_runtime.model.buy_entry_extra = 10000;
    Driver high(expensive);
    high.market();
    o = high.parent();
    CHECK(o.parent.mandate.quantity.value == 6 && o.suggested_delta.value == 4 &&
          o.decision.target.value == 6);
    CHECK(o.parent_cost.projected.total > 50000);
    auto hostile = config();
    hostile.forecast.imbalance_coefficient = std::numeric_limits<double>::quiet_NaN();
    hostile.target.risk_aversion = -1;
    Driver ignored(hostile);
    ignored.market();
    CHECK(ignored.parent().suggested_delta.value == 4);
}
void escrow() {
    Driver d;
    d.market();
    d.parent();
    d.submit();
    d.fill(1, 2);
    CHECK(d.response(EventKind::cancel_request, 1).status == Status::ok);
    auto ack = d.response(EventKind::cancel_accepted, 1);
    CHECK(ack.parent_cost.live.value == 0 && ack.parent_cost.escrow.value == 2 &&
          ack.parent_cost.available.value == 2 && ack.parent_cost.remaining.value == 4);
    const Time earlier{d.clock - 1};
    auto late = d.fill(2, 1, earlier);
    CHECK(late.status == Status::ok && late.parent_cost.remaining.value == 3 &&
          late.parent_cost.escrow.value == 1 && late.parent_cost.available.value == 2);
    CHECK(late.account.position.value == 3 && late.account.fees.value == 30 &&
          late.account.financing.value == 0);
    CHECK(std::abs(late.parent_cost.projected.entry - 3 * .03001) < 1e-14);
    Event closure{};
    closure.kind = EventKind::order_closure;
    closure.closure = {1, 9, 1, {1, 1, 1}, {3}, {d.clock}, {d.clock + 1}};
    auto closed = d.send(closure);
    CHECK(closed.status == Status::ok && closed.parent_cost.escrow.value == 1 &&
          closed.parent_cost.available.value == 2);
    CHECK(d.market(true).status == Status::ok);
    const auto account = d.core->account();
    Event rec{};
    rec.kind = EventKind::account_reconciliation;
    rec.reconciliation = {d.seq + 1,
                          9,
                          {1, 1, 1},
                          account.cash,
                          account.fees,
                          account.financing,
                          account.position,
                          account.fill_count,
                          account.correction_count,
                          account.cash_posting_count,
                          d.core->borrow_revision(),
                          {d.clock},
                          {d.clock + 1}};
    auto reconciled = d.send(rec);
    CHECK(reconciled.status == Status::ok && reconciled.parent_cost.escrow.value == 0 &&
          reconciled.parent_cost.available.value == 3 &&
          reconciled.parent_cost.remaining.value == 3);
}
void gates() {
    auto c = config();
    c.cost_runtime.available = {2000};
    Driver future(c);
    future.market();
    auto o = future.parent();
    CHECK(o.parent_cost.status == Status::future && !o.permission.may_increase &&
          o.suggested_delta.value == 0);
    c = config();
    c.cost_runtime.valid_until = {1010};
    Driver expired(c);
    expired.market();
    expired.parent();
    CHECK(expired.submit().status == Status::ok);
    CHECK(expired.core->transmission_deadline(1).value.value == 1010);
    CHECK(expired.core->transmission_status(1, {1011}) == Status::stale);
    Event timer{};
    timer.kind = EventKind::timer;
    timer.sequence = ++expired.seq;
    timer.available = {1011};
    o = expired.core->apply(timer);
    CHECK(o.parent_cost.status == Status::stale && o.generated_cancels == 1 &&
          o.account.pending_buy.value == 4 && !o.permission.may_reduce);
    c = config();
    c.cost_runtime.model.buy_entry_extra = 1e308;
    Driver invalid(c);
    invalid.market();
    o = invalid.parent();
    CHECK(o.parent_cost.status == Status::overflow && o.suggested_delta.value == 0 &&
          !o.permission.may_increase);
}
std::string report(const EventOutcome& o) {
    std::ostringstream s;
    s << std::setprecision(17);
    const auto& p = o.parent_cost;
    s << o.digest << ' ' << o.parent.mandate.quantity.value << ' ' << o.account.cash.value << ' '
      << o.account.position.value << ' ' << o.account.fees.value << ' '
      << static_cast<unsigned>(p.status) << ' ' << p.source << ' ' << p.version << ' '
      << p.horizon.value << ' ' << p.executed.value << ' ' << p.live.value << ' ' << p.escrow.value
      << ' ' << p.remaining.value << ' ' << p.available.value << ' ' << p.projected.total;
    return s.str();
}
void child(const std::filesystem::path& dir, bool create) {
    if (create) {
        auto j = DurableSession::create(dir / "account", config());
        Event e{};
        e.sequence = 1;
        e.available = {1000};
        e.kind = EventKind::observation;
        e.observation = quote();
        CHECK(j->append(e).committed);
        e = {};
        e.sequence = 2;
        e.available = {1001};
        e.kind = EventKind::parent_start;
        e.parent = {1, 8, {1, 1, 1}, Side::sell, {6}, {2000000000}, true};
        auto out = j->append(e);
        CHECK(out.committed && out.outcome.parent_cost.status == Status::ok);
        std::ofstream(dir / "expected") << report(out.outcome);
    } else {
        auto j = DurableSession::open(dir / "account");
        std::ifstream in(dir / "expected");
        std::string expected((std::istreambuf_iterator<char>(in)), {});
        CHECK(report(j->engine().last_outcome()) == expected);
        CHECK(j->engine().config().cost_runtime.horizon.value == 0 &&
              j->engine().config().tracking.mode == Mode::parent_execution);
    }
}
void recovery(const std::filesystem::path& root) {
    auto dir = root / ("parent-cost-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    for (const char* mode : {"write", "read"}) {
        auto pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            execl(executable.c_str(), executable.c_str(), mode, dir.c_str(),
                  static_cast<char*>(nullptr));
            _exit(127);
        }
        int status{};
        CHECK(waitpid(pid, &status, 0) == pid);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            throw std::invalid_argument("group dir");
        executable = argv[0];
        std::string_view g = argv[1];
        if (g == "write" || g == "read") {
            child(argv[2], g == "write");
            return 0;
        }
        if (g == "codec")
            codec();
        else if (g == "projection")
            projection();
        else if (g == "flow")
            flow();
        else if (g == "escrow")
            escrow();
        else if (g == "gates")
            gates();
        else if (g == "recovery")
            recovery(argv[2]);
        else
            throw std::invalid_argument("group");
        std::cout << g << ": " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
