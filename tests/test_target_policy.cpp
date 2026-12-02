#include "research/journal.hpp"
#include "research/target_policy.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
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
Observation quote(std::uint64_t n = 1, Time t = {1000}) {
    return {{{1, 1, 1}, n, t, t, Quality::valid, n == 1}, {100000000}, {100000000}, {1000}, {1000}};
}
Forecast forecast(const Observation& o) {
    return {o.stamp, o.stamp.available, {o.stamp.available.value + 100}, {1000}, .2, .04, .01, 1};
}
TargetPolicyConfig config() {
    return {{.02, .5, {7}}, {{50}, {100000 * money_scale}, 1}, {1}, {0}};
}
bool has(const TargetPublication& p, TargetConstraint c) {
    return (p.active_constraints & static_cast<std::uint32_t>(c)) != 0;
}
void oracle() {
    auto o = quote();
    auto f = forecast(o);
    auto c = config();
    for (int mu = -12; mu <= 12; ++mu)
        for (int q0 = -9; q0 <= 9; ++q0)
            for (int step = 1; step <= 4; ++step)
                for (int regime = 0; regime < 3; ++regime) {
                    f.mean_change = static_cast<double>(mu) * .013;
                    f.variance = regime == 0 ? 0 : regime == 1 ? 1e-300 : .03;
                    c.step = {step};
                    const auto p = publish_target({q0}, f, o, {1000}, c);
                    CHECK(p.status == Status::ok);
                    CHECK(p.target == p.candidate && p.horizon == f.horizon &&
                          p.valid_until == f.valid_until);
                    CHECK(p.lower.value <= p.target.value && p.target.value <= p.upper.value);
                    CHECK((p.target.value - q0) % step == 0);
                    const auto objective = [&](int q) {
                        const double x = q;
                        return x * f.mean_change - f.ambiguity * std::abs(x) -
                               c.target.cost_per_asset * std::abs(q - q0) -
                               .5 * c.target.risk_aversion * f.variance * x * x;
                    };
                    for (int q = -7; q <= 7; ++q)
                        if ((q - q0) % step == 0)
                            CHECK(p.objective + 1e-14 >= objective(q));
                    auto neg = f;
                    neg.mean_change = -f.mean_change;
                    const auto mirror = publish_target({-q0}, neg, o, {1000}, c);
                    CHECK(mirror.status == Status::ok);
                    CHECK(std::abs(mirror.objective - p.objective) < 1e-12);
                    // Under a tie, objective symmetry is required, not arbitrary tie direction.
                }
    f.mean_change = .2;
    f.variance = 0;
    c = config();
    c.target.limit = {max_policy_quantity};
    c.risk.max_position = {max_policy_quantity};
    c.risk.max_notional = {1000000000000000000LL};
    o.bid_size = o.ask_size = {max_policy_quantity};
    auto p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.status == Status::ok && p.target.value == max_policy_quantity);
    CHECK(has(p, TargetConstraint::zero_curvature));
    f.variance = std::numeric_limits<double>::denorm_min();
    c.target.risk_aversion = .1;
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.status == Status::ok && p.target.value == max_policy_quantity);
}
void guards() {
    auto o = quote();
    auto f = forecast(o);
    auto c = config();
    const auto check = [&](Status s) {
        auto p = publish_target({0}, f, o, {1000}, c);
        CHECK(p.status == s && p.decision_id == 0);
    };
    f.mean_change = std::numeric_limits<double>::quiet_NaN();
    check(Status::invalid);
    f = forecast(o);
    f.variance = -1;
    check(Status::invalid);
    f = forecast(o);
    f.variance = 1e308;
    c.target.risk_aversion = 1e308;
    check(Status::overflow);
    f = forecast(o);
    c = config();
    c.target.cost_per_asset = std::numeric_limits<double>::quiet_NaN();
    check(Status::invalid);
    c = config();
    c.target.cost_per_asset = -1;
    check(Status::invalid);
    c = config();
    c.step = {0};
    check(Status::invalid);
    c = config();
    c.target.limit = {max_policy_quantity + 1};
    check(Status::invalid);
    c = config();
    c.fee_per_asset = {-1};
    check(Status::invalid);
    c = config();
    c.risk.max_top_participation = 2;
    check(Status::invalid);
    c = config();
    f.available = {1001};
    check(Status::future);
    f = forecast(o);
    f.valid_until = {999};
    check(Status::stale);
    f = forecast(o);
    f.basis.identity.instrument = 2;
    check(Status::incompatible);
    f = forecast(o);
    f.model_version = 0;
    check(Status::invalid);
    f = forecast(o);
    c = config();
    c.target.limit = {0};
    c.step = {2};
    const auto impossible = publish_target({1}, f, o, {1000}, c);
    CHECK(impossible.status == Status::infeasible && impossible.reason == TargetReason::infeasible);
    c = config();
    f.mean_change = 0;
    auto p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.reason == TargetReason::ambiguity_band);
    f.mean_change = .02;
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.reason == TargetReason::cost_band);
    f.ambiguity = 0;
    f.mean_change = .005;
    c.target.cost_per_asset = 0;
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.reason == TargetReason::discrete_hold);
    CHECK(inspect_target(p, {1100}).status == Status::ok);
    const auto stale = inspect_target(p, {1101});
    CHECK(stale.status == Status::stale && stale.reason == TargetReason::expired);
    CHECK(stale.valid_until == p.valid_until && stale.created == p.created);
    CHECK(inspect_target(p, {999}).status == Status::future);
}
void bounds() {
    auto o = quote();
    auto f = forecast(o);
    f.mean_change = 100;
    auto c = config();
    auto p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.target.value == 7 && has(p, TargetConstraint::configured) &&
          has(p, TargetConstraint::upper));
    c.target.limit = {50};
    c.risk.max_position = {5};
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.target.value == 5 && has(p, TargetConstraint::position) &&
          !has(p, TargetConstraint::configured));
    c.risk.max_position = {50};
    c.risk.max_notional = {300 * money_scale};
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.target.value == 3 && has(p, TargetConstraint::notional));
    c.risk.max_notional = {100000 * money_scale};
    c.risk.max_top_participation = .004;
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.target.value == 4 && has(p, TargetConstraint::liquidity));
    c.target.limit = {4};
    c.risk.max_position = {4};
    c.risk.max_notional = {400 * money_scale};
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(has(p, TargetConstraint::configured) && has(p, TargetConstraint::position) &&
          has(p, TargetConstraint::notional) && has(p, TargetConstraint::liquidity));
    c = config();
    c.target.limit = {5};
    c.step = {4};
    f.mean_change = -100;
    p = publish_target({3}, f, o, {1000}, c);
    CHECK(p.lower.value == -5 && p.upper.value == 3 && p.target.value == -5 &&
          has(p, TargetConstraint::lower));
    c = config();
    c.target.limit = {0};
    f.mean_change = 0;
    p = publish_target({0}, f, o, {1000}, c);
    CHECK(p.reason == TargetReason::boundary_hold && has(p, TargetConstraint::lower) &&
          has(p, TargetConstraint::upper));
    o.ask.value += 2000;
    c = config();
    p = publish_target({0}, forecast(o), o, {1000}, c);
    CHECK(p.cost_per_asset == .02);
    c.target.cost_per_asset = 0;
    c.fee_per_asset = {100};
    p = publish_target({0}, forecast(o), o, {1000}, c);
    CHECK(std::abs(p.cost_per_asset - .0011) < 1e-15);
}
Event observation_event(std::uint64_t seq = 1, Time t = {1000}) {
    Event e{};
    e.sequence = seq;
    e.available = t;
    e.kind = EventKind::observation;
    e.observation = quote(seq, t);
    return e;
}
PipelineConfig session_config(bool learned = false) {
    PipelineConfig c{};
    c.forecast.ttl = {100};
    c.forecast.horizon = {1000};
    c.forecast.imbalance_coefficient = .1;
    c.published_forecast.enabled = learned;
    if (learned) {
        c.published_forecast.source = 81;
        c.published_forecast.model_version = 1;
        c.published_forecast.model_sha256[0] = 1;
        c.published_forecast.tick = {1};
        c.published_forecast.latency = c.order_latency;
    }
    return c;
}
void session() {
    auto core = std::make_unique<SessionEngine>(session_config());
    CHECK(core->valid_config());
    auto e = observation_event();
    auto out = core->apply(e);
    CHECK(out.target_policy.status == Status::ok &&
          out.target_policy.decision_id == out.decision.id);
    CHECK(out.target_policy.target == out.decision.target &&
          out.target_policy.valid_until.value == 1100);
    e = {};
    e.sequence = 2;
    e.available = {1100};
    out = core->apply(e);
    CHECK(out.target_policy.status == Status::ok);
    e.sequence = 3;
    e.available = {1101};
    out = core->apply(e);
    CHECK(out.target_policy.status == Status::stale &&
          out.target_policy.valid_until.value == 1100 && out.suggested_delta.value == 0);
    core = std::make_unique<SessionEngine>(session_config(true));
    CHECK(core->valid_config());
    e = observation_event();
    out = core->apply(e);
    CHECK(out.target_policy.status == Status::unavailable && out.decision.id == 0);
    e = {};
    e.sequence = 2;
    e.available = {1010};
    e.kind = EventKind::forecast;
    e.forecast = {81,
                  1,
                  1,
                  200,
                  session_config(true).published_forecast.model_sha256,
                  quote().stamp,
                  {1010},
                  {1040},
                  session_config(true).order_latency,
                  {1000},
                  .1,
                  .04,
                  -.1,
                  0,
                  .2,
                  ForecastOrigin::learned,
                  Status::ok,
                  false};
    out = core->apply(e);
    CHECK(out.status == Status::ok && out.target_policy.valid_until.value == 1040);
    CHECK(core->next_wakeup().value.value == 1041);
    e = {};
    e.sequence = 3;
    e.available = {1040};
    out = core->apply(e);
    CHECK(out.target_policy.status == Status::ok);
    e.sequence = 4;
    e.available = {1041};
    out = core->apply(e);
    CHECK(out.target_policy.status == Status::stale && !out.permission.may_increase);
    e = observation_event(2, {1050});
    e.sequence = 5;
    out = core->apply(e);
    CHECK(out.decision.id == 0 && out.target_policy.decision_id == 0 &&
          out.target_policy.status == Status::unavailable);
    e = {};
    e.sequence = 6;
    e.available = {1060};
    e.kind = EventKind::forecast;
    e.forecast.mean = std::numeric_limits<double>::quiet_NaN();
    out = core->apply(e);
    CHECK(out.status != Status::ok && out.target_policy.status != Status::ok &&
          out.target_policy.decision_id == 0);
    auto pc = session_config();
    pc.tracking.mode = Mode::parent_execution;
    pc.parent.source = 1;
    pc.capital.enabled = true;
    core = std::make_unique<SessionEngine>(pc);
    out = core->apply(observation_event());
    CHECK(out.target_policy.status == Status::unsupported);
    auto dd = session_config();
    dd.initial_cash = {1000000};
    dd.drawdown_limit = {1};
    core = std::make_unique<SessionEngine>(dd);
    CHECK(core->apply(observation_event()).target_policy.target.value == 0);
    // The existing full financial and forecast tests cover late fills and capital gates.
    Pipeline pipe(session_config());
    const auto step = pipe.on_observation(quote());
    CHECK(step.target_policy.decision_id == step.decision.id &&
          step.target_policy.target == step.decision.target);
}
std::string report(const TargetPublication& p) {
    std::ostringstream s;
    s << std::setprecision(17);
    target_report(s, p);
    return s.str();
}
void child(const std::filesystem::path& dir, bool create) {
    if (create) {
        auto j = DurableSession::create(dir / "account.journal", session_config());
        auto o = j->append(observation_event());
        CHECK(o.committed);
        std::ofstream(dir / "expected.json") << report(o.outcome.target_policy);
    } else {
        auto j = DurableSession::open(dir / "account.journal");
        std::ifstream in(dir / "expected.json");
        std::string expected((std::istreambuf_iterator<char>(in)), {});
        CHECK(report(j->engine().last_outcome().target_policy) == expected);
        Event e{};
        e.sequence = 2;
        e.available = {1101};
        auto o = j->append(e);
        CHECK(o.committed && o.outcome.target_policy.status == Status::stale &&
              o.outcome.suggested_delta.value == 0);
    }
}
void recovery(const std::filesystem::path& root) {
    const auto dir = root / ("recovery-" + std::to_string(getpid()));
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
            throw std::invalid_argument("group output-root");
        executable = argv[0];
        const std::string_view g = argv[1];
        if (g == "write" || g == "read") {
            child(argv[2], g == "write");
            return 0;
        }
        if (g == "oracle")
            oracle();
        else if (g == "guards")
            guards();
        else if (g == "bounds")
            bounds();
        else if (g == "session")
            session();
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
