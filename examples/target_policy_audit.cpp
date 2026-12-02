#include "research/build.hpp"
#include "research/target_policy.hpp"
#include <iomanip>
#include <iostream>
int main() {
    using namespace research;
    std::cout << std::setprecision(17);
    std::cout
        << "mu,variance,ambiguity,cost_floor,gamma,cap,max_position,max_notional,participation,fee,"
           "bid,ask,bid_size,ask_size,current,step,status,reason,target,lower,upper,objective,"
           "effective_cost,curvature,constraints,created,valid_until,horizon\n";
    for (int mu = -12; mu <= 12; ++mu)
        for (int q = -9; q <= 9; ++q)
            for (int step = 1; step <= 4; ++step)
                for (int regime = 0; regime < 10; ++regime) {
                    Observation o{{{1, 1, 1}, 1, {1000}, {1000}, Quality::valid, true},
                                  {100000000},
                                  {100000000},
                                  {160},
                                  {40}};
                    Forecast f{o.stamp, {1000}, {1100}, {1000}, static_cast<double>(mu) * .013,
                               .03,     .01,    1};
                    TargetPolicyConfig c{
                        {.02, .5, {7}}, {{50}, {100000 * money_scale}, 1}, {step}, {0}};
                    if (regime == 0)
                        f.variance = 0;
                    if (regime == 1)
                        f.variance = 1e-300;
                    if (regime == 3)
                        c.risk.max_position = {5};
                    if (regime == 4)
                        c.risk.max_notional = {300 * money_scale};
                    if (regime == 5)
                        c.risk.max_top_participation = .1;
                    if (regime == 6) {
                        c.target.limit = {4};
                        c.risk.max_position = {4};
                        c.risk.max_notional = {400 * money_scale};
                        c.risk.max_top_participation = .1;
                    }
                    if (regime == 7)
                        c.target.limit = {0};
                    if (regime == 8) {
                        o.ask.value += 2000;
                        c.target.cost_per_asset = 0;
                        c.fee_per_asset = {100};
                    }
                    if (regime == 9) {
                        f.mean_change = 0;
                        f.ambiguity = 0;
                        c.target.cost_per_asset = 0;
                    }
                    const auto p = publish_target({q}, f, o, {1000}, c);
                    std::cout << f.mean_change << ',' << f.variance << ',' << f.ambiguity << ','
                              << c.target.cost_per_asset << ',' << c.target.risk_aversion << ','
                              << c.target.limit.value << ',' << c.risk.max_position.value << ','
                              << c.risk.max_notional.value << ',' << c.risk.max_top_participation
                              << ',' << c.fee_per_asset.value << ',' << o.bid.value << ','
                              << o.ask.value << ',' << o.bid_size.value << ',' << o.ask_size.value
                              << ',' << q << ',' << step << ',' << static_cast<unsigned>(p.status)
                              << ',' << static_cast<unsigned>(p.reason) << ',' << p.target.value
                              << ',' << p.lower.value << ',' << p.upper.value << ',' << p.objective
                              << ',' << p.cost_per_asset << ',' << p.curvature << ','
                              << p.active_constraints << ',' << p.created.value << ','
                              << p.valid_until.value << ',' << p.horizon.value << '\n';
                }
}
