#include "research/cost_policy.hpp"
#include <iomanip>
#include <iostream>
int main() {
    using namespace research;
    std::cout << std::setprecision(17);
    std::cout << "mu,variance,ambiguity,gamma,floor,entry_buy,entry_sell,exit_buy,exit_sell,adjust,"
                 "borrow_rate,horizon,bid,ask,fee,current,step,cap,status,target,objective,entry_"
                 "cost,adjust_cost,exit_cost,borrow_cost,total_cost,adjusted_mean,adjusted_"
                 "ambiguity,average_change\n";
    const Permission normal{OperationalState::normal, Status::ok, true, true};
    for (int mu = -10; mu <= 10; ++mu)
        for (int pos = -9; pos <= 9; ++pos)
            for (int step = 1; step <= 4; ++step)
                for (int variant = 0; variant < 8; ++variant) {
                    Observation o{{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                                  {100000000},
                                  {100000000},
                                  {1000},
                                  {1000}};
                    Forecast f{
                        o.stamp, {1000}, {1100}, {1000000000}, static_cast<double>(mu) * .017,
                        .03,     .01,    1};
                    CostPolicyConfig c{};
                    c.target = {.02, .5, {7}};
                    c.risk = {{50}, {100000 * money_scale}, 1};
                    c.tracking.max_child = {step * 2};
                    c.step = {step};
                    if (variant == 0)
                        f.variance = 0;
                    if (variant == 1)
                        f.variance = 1e-300;
                    if (variant == 2)
                        c.costs.buy_entry_extra = .03;
                    if (variant == 3)
                        c.costs.sell_entry_extra = .04;
                    if (variant == 4)
                        c.costs.sell_exit_extra = .025;
                    if (variant == 5)
                        c.costs.short_borrow_per_asset_second = .1;
                    if (variant == 6) {
                        o.ask.value += 2000;
                        c.costs.fee_per_asset = {100};
                        c.costs.buy_entry_extra = .003;
                        c.costs.sell_entry_extra = .007;
                        c.costs.buy_exit_extra = .002;
                        c.costs.sell_exit_extra = .006;
                        c.costs.readjustment = .005;
                        c.costs.short_borrow_per_asset_second = .003;
                        f.horizon = {2500000000};
                    }
                    if (variant == 7)
                        c.target.limit = {0};
                    Account a{};
                    a.position = {pos};
                    const auto d = cost_decision(a, f, o, {1000}, normal, c);
                    const auto& m = c.costs;
                    std::cout << f.mean_change << ',' << f.variance << ',' << f.ambiguity << ','
                              << c.target.risk_aversion << ',' << c.target.cost_per_asset << ','
                              << m.buy_entry_extra << ',' << m.sell_entry_extra << ','
                              << m.buy_exit_extra << ',' << m.sell_exit_extra << ','
                              << m.readjustment << ',' << m.short_borrow_per_asset_second << ','
                              << f.horizon.value << ',' << o.bid.value << ',' << o.ask.value << ','
                              << m.fee_per_asset.value << ',' << pos << ',' << step << ','
                              << c.target.limit.value << ',' << static_cast<unsigned>(d.status)
                              << ',' << d.policy.target.value << ',' << d.policy.objective << ','
                              << d.projected.entry << ',' << d.projected.readjustment << ','
                              << d.projected.exit << ',' << d.projected.borrow << ','
                              << d.projected.total << ',' << d.adjusted_mean << ','
                              << d.adjusted_ambiguity << ',' << d.average_change_cost << '\n';
                }
}
