#include "../scenarios/paired_fixture.hpp"
#include <cmath>
#include <iostream>
using namespace research;
using namespace research::qualification;
int main() {
    try {
        unsigned checks{};
        const auto check = [&](bool ok) {
            ++checks;
            if (!ok)
                throw std::runtime_error("cost unit invariance");
        };
        auto cfg = paired_config(false);
        cfg.account.risk.max_top_participation = 1;
        cfg.account.cost_runtime = {
            true,
            901,
            1,
            {0},
            {UINT64_MAX},
            cfg.account.forecast.horizon,
            {.003, .004, .002, .003, .001, .0001, cfg.account.fee_per_asset}};
        Event e{};
        e.kind = EventKind::observation;
        e.sequence = 1;
        e.available = {1000};
        e.observation = {{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                         {100 * money_scale},
                         {100 * money_scale},
                         {160},
                         {40}};
        Account a{};
        a.position = {4};
        const Permission normal{OperationalState::normal, Status::ok, true, true};
        const auto f = forecast_imbalance(e.observation, e.available, cfg.account.forecast);
        check(static_cast<bool>(f));
        const auto original =
            cost_decision(a, f.value, e.observation, e.available, normal,
                          {cfg.account.target, cfg.account.risk, cfg.account.tracking,
                           cfg.account.quantity_step, cfg.account.cost_runtime.model});
        check(original.status == Status::ok);
        for (Rational money : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
            for (Rational quantity : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
                for (unsigned tick : {1U, 2U})
                    for (unsigned lot : {1U, 2U}) {
                        UnitTransform s{money, quantity, tick, lot};
                        auto c = rescale_source_config(cfg, s, 777);
                        check(static_cast<bool>(c));
                        auto bytes = encode_source_config(c.value);
                        check(static_cast<bool>(bytes));
                        auto back = decode_source_config(bytes.value.view());
                        check(static_cast<bool>(back));
                        const auto& p = back.value.account;
                        check(valid_cost_runtime(p.cost_runtime, p.tracking.mode,
                                                 p.forecast.horizon, p.fee_per_asset));
                        check(p.cost_runtime.model.fee_per_asset == p.fee_per_asset &&
                              p.cost_runtime.source == 901 && p.cost_runtime.version == 1);
                        auto event = rescale_event(e, s);
                        check(static_cast<bool>(event));
                        auto forecast = forecast_imbalance(event.value.observation,
                                                           event.value.available, p.forecast);
                        check(static_cast<bool>(forecast));
                        Account scaled{};
                        scaled.position = {exact_scale(a.position.value, quantity).value};
                        auto result = cost_decision(
                            scaled, forecast.value, event.value.observation, event.value.available,
                            normal,
                            {p.target, p.risk, p.tracking, p.quantity_step, p.cost_runtime.model});
                        check(result.status == Status::ok);
                        check(result.policy.target.value *
                                  static_cast<std::int64_t>(quantity.denominator) ==
                              original.policy.target.value *
                                  static_cast<std::int64_t>(quantity.numerator));
                        const double factor = static_cast<double>(money.numerator) /
                                              static_cast<double>(money.denominator);
                        check(std::abs(result.policy.objective / factor -
                                       original.policy.objective) < 1e-12);
                        check(std::abs(result.projected.total / factor - original.projected.total) <
                              1e-12);
                    }
        auto invalid = cfg;
        invalid.account.cost_runtime.model.readjustment = -1;
        check(!rescale_source_config(invalid, {}, 777));
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
