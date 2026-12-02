#include "research/journal.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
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
    c.forecast = {{1000000000}, {100}, .2, .03, .01};
    c.target = {.02, .5, {7}};
    c.risk = {{10}, {10000 * money_scale}, 1};
    c.tracking.max_child = {4};
    c.fee_per_asset = {0};
    c.order_latency = {10};
    c.capital.enabled = true;
    c.capital.max_short = {10};
    c.cost_runtime = {
        true, 901, 1, {0}, {2000}, c.forecast.horizon, {.03, .04, .02, .025, .005, .003, {0}}};
    return c;
}
Observation quote(std::uint64_t n = 1, Time t = {1000}, bool buy = true) {
    return {{{1, 1, 1}, n, t, t, Quality::valid, n == 1},
            {100 * money_scale},
            {100 * money_scale},
            {buy ? 160 : 40},
            {buy ? 40 : 160}};
}
Event market(std::uint64_t seq = 1, Time t = {1000}, bool buy = true) {
    Event e{};
    e.sequence = seq;
    e.available = t;
    e.kind = EventKind::observation;
    e.observation = quote(seq, t, buy);
    return e;
}
struct Driver {
    std::unique_ptr<SessionEngine> core;
    std::uint64_t seq{};
    explicit Driver(PipelineConfig c = config()) : core(std::make_unique<SessionEngine>(c)) {
        CHECK(core->valid_config());
    }
    EventOutcome send(Event e) {
        e.sequence = ++seq;
        return core->apply(e);
    }
    EventOutcome start() {
        return send(market());
    }
    EventOutcome response(EventKind k, std::uint64_t ref, Time t, Time ex = {}) {
        Event e{};
        e.kind = k;
        e.reference = ref;
        e.available = t;
        e.exchange = ex;
        return send(e);
    }
    EventOutcome submit() {
        auto o = core->last_outcome();
        Event e{};
        e.kind = EventKind::submit;
        e.available = core->now();
        e.order = {1, o.decision.id, {1, 1, 1}, Side::buy, {2}, e.available};
        return send(e);
    }
};
void configuration() {
    auto c = config();
    auto e = encode_config(c);
    CHECK(e && e.value.size == 474 && e.value.bytes[0] == std::byte{10});
    auto d = decode_config(e.value.view());
    CHECK(d && d.value.cost_runtime.enabled && d.value.cost_runtime.source == 901);
    CHECK(d.value.cost_runtime.model.short_borrow_per_asset_second == .003);
    CHECK(encode_config(d.value).value.bytes == e.value.bytes);
    for (std::size_t n = 0; n < e.value.size; ++n)
        CHECK(!decode_config(e.value.view().first(n)));
    auto bad = e.value;
    bad.bytes[0] = std::byte{11};
    CHECK(!decode_config(bad.view()));
    bad = e.value;
    bad.bytes[bad.size++] = std::byte{0};
    CHECK(!decode_config(bad.view()));
    c.cost_runtime = {};
    auto legacy = encode_config(c);
    CHECK(legacy && legacy.value.size == 378 && legacy.value.bytes[0] == std::byte{9});
    CHECK(!decode_config(legacy.value.view()).value.cost_runtime.enabled);
    c = config();
    c.cost_runtime.source = 0;
    CHECK(!encode_config(c) && !std::make_unique<SessionEngine>(c)->valid_config());
    c = config();
    c.cost_runtime.model.fee_per_asset = {1};
    CHECK(!encode_config(c));
    c = config();
    c.cost_runtime.horizon.value++;
    CHECK(!encode_config(c));
    c = config();
    c.cost_runtime.valid_until = {0};
    c.cost_runtime.available = {1};
    CHECK(!encode_config(c));
    c = config();
    c.tracking.mode = Mode::parent_execution;
    CHECK(!encode_config(c));
    c = config();
    c.cost_runtime.enabled = false;
    CHECK(!encode_config(c));
}
void flow() {
    Driver d;
    auto o = d.start();
    CHECK(o.status == Status::ok && o.cost_status == Status::ok);
    CHECK(o.cost_source == 901 && o.cost_version == 1 &&
          o.cost_policy.policy.decision_id == o.decision.id);
    Forecast f{quote().stamp, {1000}, {1100}, {1000000000}, .12, .03, .01, 1};
    double best = -1e30;
    std::int64_t chosen{};
    for (int q = -7; q <= 7; ++q) {
        const double x = q, entry = (q > 0 ? .05 : .06) * std::abs(x),
                     exit = (q > 0 ? .025 : .02) * std::abs(x),
                     borrow = q < 0 ? .003 * std::abs(x) : 0;
        const double j = .12 * x - .01 * std::abs(x) - .5 * .5 * .03 * x * x - entry -
                         .005 * std::abs(x) - exit - borrow;
        if (j > best) {
            best = j;
            chosen = q;
        }
    }
    CHECK(o.decision.target.value == chosen &&
          std::abs(o.cost_policy.policy.objective - best) < 1e-12);
    CHECK(o.account.fees.value == 0 && o.account.financing.value == 0);
    auto expensive = config();
    expensive.cost_runtime.model.sell_exit_extra = 1;
    Driver high(expensive);
    CHECK(high.start().decision.target.value == 0);
    (void)f;
}
void expiry() {
    auto c = config();
    c.cost_runtime.valid_until = {1040};
    Driver d(c);
    auto o = d.start();
    CHECK(o.target_policy.valid_until.value == 1040);
    CHECK(d.core->next_wakeup().value.value == 1041);
    CHECK(d.submit().status == Status::ok);
    CHECK(d.core->transmission_deadline(1).value.value == 1040);
    CHECK(d.core->transmission_status(1, {1040}) == Status::ok);
    CHECK(d.core->transmission_status(1, {1041}) == Status::stale);
    o = d.response(EventKind::timer, 0, {1041});
    CHECK(o.generated_cancels == 1 && o.account.pending_buy.value == 2);
    CHECK(o.cost_status == Status::stale && !o.permission.may_reduce &&
          o.target_policy.status == Status::stale);
    c = config();
    c.cost_runtime.available = {1001};
    Driver future(c);
    o = future.start();
    CHECK(o.status == Status::future && o.decision.id == 0);
}
void cancel() {
    Driver d;
    CHECK(d.start().decision.target.value > 0);
    CHECK(d.submit().status == Status::ok);
    CHECK(d.response(EventKind::transmitted, 1, {1001}).status == Status::ok);
    CHECK(d.response(EventKind::accepted, 1, {1002}, {1001}).status == Status::ok);
    auto o = d.send(market(2, {1010}, false));
    CHECK(o.status == Status::ok && o.decision.target.value < 0);
    CHECK(o.generated_cancels == 1 && o.commitment.cancel_buys && o.suggested_delta.value == 0 &&
          o.account.pending_buy.value == 2);
    Event e{};
    e.kind = EventKind::cancel_transmitted;
    e.reference = 1;
    e.available = {1011};
    CHECK(d.send(e).status == Status::ok);
    e = {};
    e.kind = EventKind::fill;
    e.available = {1012};
    e.fill = {1, 1, {1, 1, 1}, {1}, {100 * money_scale}, {0}, {1010}, {1012}};
    o = d.send(e);
    CHECK(o.status == Status::ok && o.account.position.value == 1 &&
          o.account.pending_buy.value == 1 && o.suggested_delta.value == 0);
    o = d.response(EventKind::cancel_accepted, 1, {1013}, {1011});
    CHECK(o.status == Status::ok && o.account.pending_buy.value == 0 &&
          o.suggested_delta.value < 0);
    CHECK(o.cost_policy.policy.current.value == 0 && o.account.position.value == 1);
    CHECK(o.account.financing.value == 0 && o.account.fees.value == 0);
    Driver unsent;
    unsent.start();
    unsent.submit();
    o = unsent.send(market(2, {1010}));
    CHECK(o.generated_cancels == 1 && o.account.pending_buy.value == 2);
}
void learned() {
    auto c = config();
    c.published_forecast = {true, false, 81, 1, 128, {}, {0}, c.order_latency, {1}};
    c.published_forecast.model_sha256[0] = 1;
    Driver d(c);
    CHECK(d.start().decision.id == 0);
    Event e{};
    e.kind = EventKind::forecast;
    e.available = {1010};
    e.forecast = {81,
                  1,
                  1,
                  200,
                  c.published_forecast.model_sha256,
                  quote().stamp,
                  {1010},
                  {1050},
                  c.order_latency,
                  c.forecast.horizon,
                  .12,
                  .03,
                  -.1,
                  0,
                  .2,
                  ForecastOrigin::learned,
                  Status::ok,
                  false};
    auto o = d.send(e);
    CHECK(o.status == Status::ok && o.cost_policy.policy.decision_id == o.decision.id &&
          o.target_policy.valid_until.value == 1050);
    CHECK(d.send(market(2, {1020})).status == Status::ok);
    CHECK(d.core->last_outcome().cost_policy.policy.decision_id == 0 &&
          d.core->last_outcome().decision.id == 0);
}
void pipeline() {
    auto c = config();
    Pipeline p(c);
    auto o = p.on_observation(quote());
    CHECK(o.status == Status::ok && o.cost_policy.status == Status::ok);
    Driver d(c);
    CHECK(o.decision.target == d.start().decision.target);
    CHECK(!p.on_timer({2001}).may_increase);
    auto next = p.on_observation(quote(2, {2001}));
    CHECK(next.status == Status::stale && next.submitted.id == 0);
}
std::string report(const EventOutcome& o) {
    std::ostringstream s;
    s << std::setprecision(17);
    target_report(s, o.target_policy);
    s << '\n'
      << o.digest << ' ' << o.cost_source << ' ' << o.cost_version << ' '
      << o.cost_policy.projected.total << ' ' << o.cost_policy.adjusted_mean << ' '
      << o.cost_policy.adjusted_ambiguity;
    return s.str();
}
void child(const std::filesystem::path& dir, bool create) {
    if (create) {
        auto j = DurableSession::create(dir / "account", config());
        auto x = j->append(market());
        CHECK(x.committed);
        std::ofstream(dir / "expected") << report(x.outcome);
    } else {
        auto j = DurableSession::open(dir / "account");
        std::ifstream in(dir / "expected");
        std::string expected((std::istreambuf_iterator<char>(in)), {});
        CHECK(j->engine().config().cost_runtime.enabled &&
              report(j->engine().last_outcome()) == expected);
        Event e{};
        e.sequence = 2;
        e.available = {2001};
        auto o = j->append(e);
        CHECK(o.committed && o.outcome.cost_status == Status::stale &&
              !o.outcome.permission.may_increase);
    }
}
void recovery(const std::filesystem::path& root) {
    auto dir = root / ("cost-runtime-" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    for (const char* m : {"write", "read"}) {
        auto pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            execl(executable.c_str(), executable.c_str(), m, dir.c_str(),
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
            throw std::invalid_argument("group output");
        executable = argv[0];
        std::string_view g = argv[1];
        if (g == "write" || g == "read") {
            child(argv[2], g == "write");
            return 0;
        }
        if (g == "config")
            configuration();
        else if (g == "flow")
            flow();
        else if (g == "expiry")
            expiry();
        else if (g == "cancel")
            cancel();
        else if (g == "learned")
            learned();
        else if (g == "pipeline")
            pipeline();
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
