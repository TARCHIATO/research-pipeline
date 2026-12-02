#include "../scenarios/paired_fixture.hpp"
#include "research/parent_cost.hpp"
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
                throw std::runtime_error("parent cost unit invariance");
        };
        auto cfg = paired_config(true);
        cfg.account.cost_runtime = {
            true,
            901,
            1,
            {0},
            {UINT64_MAX},
            {0},
            {.003, .004, .002, .003, .001, .0001, cfg.account.fee_per_asset}};
        Event e{};
        e.kind = EventKind::observation;
        e.sequence = 1;
        e.available = {1000000000};
        e.observation = {{{1, 1, 1}, 1, e.available, e.available, Quality::valid, true},
                         {100 * money_scale},
                         {100 * money_scale},
                         {160},
                         {40}};
        ParentView parent{};
        parent.mandate = {1, 8, {1, 1, 1}, Side::sell, {8}, {2000000000}, true};
        parent.phase = ParentPhase::active;
        parent.live = {4};
        parent.remaining = {8};
        parent.available = {4};
        Account a{};
        a.position = {4};
        auto original =
            project_parent_costs(parent, a, e.observation, e.available, cfg.account.cost_runtime);
        check(original.status == Status::ok);
        for (Rational money : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
            for (Rational quantity : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
                for (unsigned tick : {1U, 2U})
                    for (unsigned lot : {1U, 2U}) {
                        UnitTransform scale{money, quantity, tick, lot};
                        auto c = rescale_source_config(cfg, scale, 777);
                        check(static_cast<bool>(c));
                        auto bytes = encode_source_config(c.value);
                        check(static_cast<bool>(bytes));
                        auto back = decode_source_config(bytes.value.view());
                        check(static_cast<bool>(back));
                        check(back.value.account.cost_runtime.horizon.value == 0 &&
                              back.value.account.tracking.mode == Mode::parent_execution);
                        auto q = rescale_event(e, scale);
                        check(static_cast<bool>(q));
                        auto p = parent;
                        for (auto* value : {&p.mandate.quantity.value, &p.live.value,
                                            &p.remaining.value, &p.available.value})
                            *value = exact_scale(*value, quantity).value;
                        auto account = a;
                        account.position = {exact_scale(a.position.value, quantity).value};
                        const auto out =
                            project_parent_costs(p, account, q.value.observation, e.available,
                                                 back.value.account.cost_runtime);
                        check(out.status == Status::ok);
                        const double factor = static_cast<double>(money.numerator) /
                                              static_cast<double>(money.denominator);
                        check(std::abs(out.projected.total / factor - original.projected.total) <
                              1e-12);
                        check(out.projected.exit == 0 && out.horizon == original.horizon);
                        check(out.terminal.value *
                                  static_cast<std::int64_t>(quantity.denominator) ==
                              original.terminal.value *
                                  static_cast<std::int64_t>(quantity.numerator));
                    }
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
