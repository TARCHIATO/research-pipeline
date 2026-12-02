#pragma once
#include "research/risk_shock.hpp"
#include "schedule_fixture.hpp"
namespace research::qualification {
struct ShockCase final {
    std::uint64_t id{};
    std::int64_t reference{2}, sign{1}, sigma{1000000}, gap{}, half_spread{10},
        announced_volume{80}, execution_volume{80};
    std::uint64_t latency{2};
};
inline constexpr std::uint64_t shock_case_count = 3456;
template <class F> void for_each_shock(F&& f) {
    std::uint64_t id{};
    for (auto q : {1, 2, 4, 8})
        for (auto sign : {-1, 1})
            for (auto sigma : {500000, 1000000, 4000000, 8000000})
                for (auto gap : {0, 1000000, 10000000})
                    for (auto spread : {10, 100000})
                        for (auto volume : {10, 80, 1000})
                            for (auto ratio : {0, 250000, 1000000})
                                for (auto latency : {2ULL, 5ULL})
                                    f(ShockCase{++id, q, sign, sigma, gap, spread, volume,
                                                static_cast<std::int64_t>(volume) * ratio / 1000000,
                                                latency});
}
inline risk_shock::Calibration prepare_shock(ScheduleFixture& f, const ShockCase& c) {
    auto& in = f.input;
    in.risk.budget.risk_money = {c.reference * 1000000};
    in.observation.bid = {100000000 - c.sign * c.gap - c.half_spread};
    in.observation.ask = {100000000 - c.sign * c.gap + c.half_spread};
    in.inputs.sigma_h = {c.sigma};
    in.inputs.market_volume = {c.announced_volume};
    in.inputs.liquidation_cost = {c.half_spread + 100};
    in.order_latency = {c.latency};
    if (in.pacer.publish({c.announced_volume / 10}, in.valid_until, in.now) != Status::ok)
        throw std::runtime_error("shock publication");
    const auto cal = risk_shock::calibrate({c.reference}, {1000000}, {100000000});
    if (!cal)
        throw std::runtime_error("shock calibration");
    return cal.value;
}
} // namespace research::qualification
