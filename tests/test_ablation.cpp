#include "../scenarios/paired_fixture.hpp"
#include "research/ablation.hpp"
#include "research/journal.hpp"
#include "research/source_journal.hpp"
#include "research/unit_transform.hpp"
#include <cmath>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>
using namespace research;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void codec() {
    for (unsigned v = 0; v < 4; ++v)
        for (unsigned gain = 1; gain <= 8; ++gain) {
            ablation::Config c{};
            c.selection = {
                static_cast<DecisionVariant>(v), {v == 1 ? 8 : 0}, static_cast<std::uint8_t>(gain)};
            auto cfg = ablation::configuration(c);
            auto wire = encode_config(cfg);
            CHECK(wire);
            const bool standard = default_decision_policy(c.selection);
            CHECK(wire.value.size == (standard ? 474U : 485U));
            auto back = decode_config(wire.value.view());
            CHECK(back && back.value.decision_policy == cfg.decision_policy);
            CHECK(encode_config(back.value).value.bytes == wire.value.bytes);
            if (!standard) {
                for (std::size_t n = 0; n < wire.value.size; ++n)
                    CHECK(!decode_config(wire.value.view().first(n)));
                auto bad = wire.value;
                bad.bytes[484] = std::byte{2};
                CHECK(!decode_config(bad.view()));
            }
            cfg.cost_updates = true;
            CHECK(decode_config(encode_config(cfg).value.view()).value.cost_updates);
            cfg.tracking.mode = Mode::parent_execution;
            CHECK(!encode_config(cfg) || standard);
        }
    auto cfg = ablation::configuration({});
    cfg.decision_policy.fixed_sign_size = {1};
    CHECK(!encode_config(cfg));
}
void matrix() {
    for (unsigned v = 0; v < 4; ++v)
        for (unsigned gain : {1U, 4U, 8U})
            for (int q0 = -4; q0 <= 4; ++q0)
                for (double mu : {-.003, -.0005, 0., .0005, .003}) {
                    ablation::Config c{};
                    c.selection = {static_cast<DecisionVariant>(v),
                                   {v == 1 ? 8 : 0},
                                   static_cast<std::uint8_t>(gain)};
                    auto cfg = ablation::configuration(c);
                    auto q = ablation::market(ablation::Family::informative, 7, 64)[0];
                    Account a{};
                    a.position = {q0};
                    Forecast f{q.stamp,
                               q.stamp.available,
                               {q.stamp.available.value + 1000000},
                               cfg.forecast.horizon,
                               mu,
                               .000002,
                               .0003,
                               1};
                    CostPolicyConfig p{
                        cfg.target, cfg.risk, cfg.tracking, {1}, cfg.cost_runtime.model,
                        c.selection};
                    const auto x =
                        cost_decision(a, f, q, q.stamp.available,
                                      {OperationalState::normal, Status::ok, true, true}, p);
                    CHECK(x.status == Status::ok);
                    auto costs = x.costs;
                    auto ff = f;
                    if (v == 2)
                        costs.buy_entry = costs.sell_entry = costs.readjustment = costs.long_exit =
                            costs.short_exit = costs.short_borrow = 0;
                    if (v == 3)
                        ff.ambiguity = 0;
                    std::int64_t best = -8;
                    double score = cost_objective({best}, a.position, ff, 200, costs);
                    for (std::int64_t z = -7; z <= 8; ++z) {
                        const auto s = cost_objective({z}, a.position, ff, 200, costs);
                        if (s > score || (s == score && (std::abs(z - q0) < std::abs(best - q0) ||
                                                         (std::abs(z - q0) == std::abs(best - q0) &&
                                                          std::abs(z) < std::abs(best))))) {
                            score = s;
                            best = z;
                        }
                    }
                    if (v == 1)
                        best = mu == 0 ? 0 : mu > 0 ? 8 : -8;
                    const auto scaled = best * static_cast<std::int64_t>(gain);
                    best = -8;
                    for (std::int64_t z = -7; z <= 8; ++z) {
                        const auto d = std::abs(8 * z - scaled), old = std::abs(8 * best - scaled);
                        if (d < old || (d == old && (std::abs(z - q0) < std::abs(best - q0) ||
                                                     (std::abs(z - q0) == std::abs(best - q0) &&
                                                      std::abs(z) < std::abs(best)))))
                            best = z;
                    }
                    CHECK(x.policy.target.value == best);
                    CHECK(x.projected.total == project_costs(a.position, {best}, x.costs).total);
                }
}
void runner() {
    for (unsigned m = 0; m < 5; ++m)
        for (unsigned v = 0; v < 4; ++v) {
            ablation::Config c{};
            c.points = 64;
            c.mean = static_cast<ablation::MeanCase>(m);
            c.selection = {static_cast<DecisionVariant>(v), {v == 1 ? 8 : 0}, 8};
            ablation::Runner r(c);
            auto q = ablation::market(ablation::Family::informative, 7123, 64);
            ablation::Row last{};
            std::int64_t peak = 1000 * money_scale, dd = 0;
            std::uint64_t exposure = 0;
            std::int64_t previous = 0;
            for (std::size_t k = 0; k < q.size(); ++k) {
                last = r.step(q[k]);
                if (k)
                    exposure += static_cast<std::uint64_t>(std::abs(previous)) * 100000;
                previous = last.account.position.value;
                auto equity = last.account.cash.value +
                              previous * (previous >= 0 ? q[k].bid.value : q[k].ask.value) -
                              std::abs(previous) * c.fee_per_asset.value;
                peak = std::max(peak, equity);
                dd = std::max(dd, peak - equity);
                CHECK(last.equity.value == equity && last.drawdown.value == dd &&
                      last.absolute_inventory_ns == exposure);
            }
            const auto s = r.summary(last);
            CHECK(s.pnl.value == s.gross_mid_pnl.value - s.spread_cost.value - s.fees.value -
                                     s.closing_fee_reserve.value);
            if (m == 0)
                CHECK(s.turnover == 0 && s.pnl.value == 0);
        }
}
void recovery(const std::filesystem::path& root, const char* exe) {
    auto path = root / ("variant-" + std::to_string(getpid()));
    std::filesystem::create_directories(path);
    path /= "account";
    std::uint64_t digest{};
    {
        ablation::Config c{};
        c.selection = {DecisionVariant::without_costs, {}, 4};
        auto j = DurableSession::create(path, ablation::configuration(c));
        auto quotes = ablation::market(ablation::Family::informative, 43, 64);
        Event e{};
        e.sequence = 1;
        e.available = quotes[0].stamp.available;
        e.kind = EventKind::observation;
        e.observation = quotes[0];
        auto out = j->append(e);
        CHECK(out.committed && out.outcome.status == Status::ok);
        digest = j->engine().digest();
    }
    const auto pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        execl(exe, exe, "read", path.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    int status{};
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    auto j = DurableSession::open(path);
    CHECK(j->engine().digest() == digest &&
          j->engine().config().decision_policy.exposure_eighths == 4);
}
void units() {
    for (unsigned v = 1; v <= 3; ++v) {
        auto c = qualification::paired_config(false);
        c.account.cost_runtime = {true, 930, 1, {0}, {UINT64_MAX}, c.account.forecast.horizon, {}};
        c.account.cost_runtime.model.fee_per_asset = c.account.fee_per_asset;
        c.account.decision_policy = {static_cast<DecisionVariant>(v), {v == 1 ? 8 : 0}, 4};
        for (Rational a : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
            for (Rational b : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}}) {
                auto out = rescale_source_config(c, {a, b, 1, 1}, 777);
                CHECK(out && out.value.account.decision_policy.exposure_eighths == 4);
                CHECK(out.value.account.decision_policy.fixed_sign_size.value ==
                      exact_scale(c.account.decision_policy.fixed_sign_size.value, b).value);
                auto bytes = encode_source_config(out.value);
                CHECK(bytes && decode_source_config(bytes.value.view()));
            }
    }
    auto c = qualification::paired_config(false);
    c.account.forecast.variance = .000002;
    c.account.forecast.ambiguity = .0003;
    c.account.target = {0, 200, {8}};
    c.account.risk = {{8}, {900 * money_scale}, .1};
    c.account.fee_per_asset = {160};
    c.account.cost_runtime = {true, 930, 1, {0}, {UINT64_MAX}, c.account.forecast.horizon, {}};
    c.account.cost_runtime.model.fee_per_asset = {160};
    c.account.decision_policy = {DecisionVariant::full, {}, 1};
    Event event{};
    event.kind = EventKind::observation;
    event.observation = ablation::market(ablation::Family::informative, 7, 64)[0];
    event.observation.bid = event.observation.ask = {100 * money_scale};
    for (Rational money : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
        for (Rational qty : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}}) {
            auto cfg = rescale_source_config(c, {money, qty, 1, 1}, 777);
            auto e = rescale_event(event, {money, qty, 1, 1});
            CHECK(cfg && e);
            const auto& p = cfg.value.account;
            Account account{};
            account.position = {exact_scale(4, qty).value};
            const double factor =
                (static_cast<double>(money.numerator) / static_cast<double>(money.denominator)) /
                (static_cast<double>(qty.numerator) / static_cast<double>(qty.denominator));
            Forecast f{e.value.observation.stamp,
                       e.value.observation.stamp.available,
                       {1001000000},
                       p.forecast.horizon,
                       .0022 * factor,
                       p.forecast.variance,
                       p.forecast.ambiguity,
                       1};
            const auto out = cost_decision(account, f, e.value.observation, f.available,
                                           {OperationalState::normal, Status::ok, true, true},
                                           {p.target, p.risk, p.tracking, p.quantity_step,
                                            p.cost_runtime.model, p.decision_policy});
            CHECK(out.status == Status::ok && out.policy.target.value == 0);
        }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 3)
            throw std::runtime_error("group path");
        const std::string g = argv[1];
        if (g == "codec")
            codec();
        else if (g == "matrix")
            matrix();
        else if (g == "runner")
            runner();
        else if (g == "units")
            units();
        else if (g == "recovery")
            recovery(argv[2], argv[0]);
        else if (g == "read") {
            auto j = DurableSession::open(argv[2]);
            CHECK(j->engine().config().decision_policy.variant == DecisionVariant::without_costs);
        } else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
