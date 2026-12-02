#include "kinetic/pipeline/KineticPipeline.h"
#include "research/legacy_dimensions.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
using namespace research;
using namespace research::dimensional;
unsigned checks{};
void check(bool x, const char* expression, int line) {
    ++checks;
    if (!x)
        throw std::runtime_error(std::string(expression) + " line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
bool near(double a, double b, double tolerance = 1e-10) {
    return std::abs(a - b) <= tolerance * std::max({1e-15, std::abs(a), std::abs(b)});
}
NativeUnitContract contract() {
    return {1,
            4,
            {1, 1, 1},
            {10'000},
            {100},
            256,
            {5'896'800},
            {1000},
            {10'000},
            true,
            StressConvention::dimensionless_diagnostic};
}
kinetic_hjb::EngineConfig config() {
    return {.eta_0 = 2,
            .alpha = .3,
            .risk_aversion = .01,
            .time_horizon_seconds = 10,
            .terminal_penalty = .5,
            .rho_min = .1,
            .eta_min = .01,
            .eta_max = 100,
            .max_state_age_ns = 1000};
}
Stamp stamp() {
    return {{1, 1, 1}, 1, {100}, {105}, Quality::valid, true};
}
kinetic::features::FeatureSnapshot features() {
    kinetic::features::FeatureSnapshot f{};
    f.bid_depth = 5;
    f.ask_depth = 3;
    f.valid = true;
    return f;
}
MacroInput input(const NativeDimensionBridge& bridge) {
    const auto in = bridge.micro(features(), stamp(), {100 * money_scale}, {2}, {.2}, {105});
    CHECK(in);
    return in.value;
}
macro_scale_bridge::MacroSignal signal() {
    return {.timestamp_ns = 100,
            .tau_star_ms = 128,
            .sigma_realized = .2,
            .status = macro_scale_bridge::EngineStatus::READY};
}
void boundary() {
    auto c = contract();
    NativeDimensionBridge bridge(c);
    const auto in = input(bridge);
    const auto native = signal();
    auto cfg = config();
    const auto converted = bridge.macro(native, in, c.year, cfg, {105});
    CHECK(converted && near(converted.value.macro_volatility, 20 / std::sqrt(c.year.value)));
    CHECK(converted.value.timestamp_ns == 100 && near(converted.value.rho_lob, 800 / 2.56));
    DimensionedM5<> m5(c, cfg);
    CHECK(m5.update(native, in, c.year, {105}));
    CHECK(m5.rate(10, 0, {1100}));
    CHECK(m5.rate(10, 0, {1101}).status == Status::stale);
    auto wrong = native;
    wrong.status = macro_scale_bridge::EngineStatus::NOT_READY;
    CHECK(!m5.update(wrong, in, c.year, {105}));
    CHECK(m5.rate(10, 0, {105}).status == Status::unavailable);
    wrong = native;
    wrong.sigma_realized = 1e9;
    CHECK(m5.update(wrong, in, c.year, {105}).status == Status::infeasible);
    CHECK(m5.rate(10, 0, {105}).status == Status::unavailable);
    wrong = native;
    wrong.timestamp_ns = 99;
    CHECK(bridge.macro(wrong, in, c.year, cfg, {105}).status == Status::incompatible);
    CHECK(bridge.macro(native, in, {c.year.value * 4}, cfg, {105}).status == Status::incompatible);
    auto changed = in;
    changed.experiment = 99;
    CHECK(bridge.macro(native, changed, c.year, cfg, {105}).status == Status::incompatible);
    changed = in;
    changed.basis.identity.generation = 2;
    CHECK(bridge.macro(native, changed, c.year, cfg, {105}).status == Status::incompatible);
    changed = in;
    changed.basis.exchange = {106};
    CHECK(bridge.macro(native, changed, c.year, cfg, {105}).status == Status::future);
    CHECK(bridge.macro(native, in, c.year, cfg, {10'101}).status == Status::stale);
    c.shared_monotonic_ns = false;
    CHECK(NativeDimensionBridge(c)
              .micro(features(), stamp(), {money_scale}, {0}, {.2}, {105})
              .status == Status::unavailable);
    c = contract();
    c.stress_convention = StressConvention::unknown;
    CHECK(NativeDimensionBridge(c)
              .micro(features(), stamp(), {money_scale}, {0}, {.2}, {105})
              .status == Status::unavailable);
    c = contract();
    c.schema = 2;
    CHECK(NativeDimensionBridge(c)
              .micro(features(), stamp(), {money_scale}, {0}, {.2}, {105})
              .status == Status::invalid);
    c = contract();
    c.maximum_age = {100};
    cfg.max_state_age_ns = 1000;
    DimensionedM5<> tighter(c, cfg);
    CHECK(tighter.update(native, in, c.year, {105}));
    CHECK(tighter.rate(10, 0, {200}));
    CHECK(tighter.rate(10, 0, {201}).status == Status::stale);
    auto f = features();
    f.bid_depth = -1;
    CHECK(!bridge.micro(f, stamp(), {money_scale}, {0}, {.2}, {105}));
    auto s = stamp();
    s.quality = Quality::degraded;
    CHECK(!bridge.micro(features(), s, {money_scale}, {0}, {.2}, {105}));
    s = stamp();
    s.available = {110};
    CHECK(bridge.micro(features(), s, {money_scale}, {0}, {.2}, {105}).status == Status::future);
    s = stamp();
    s.exchange.value = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1;
    s.available = s.exchange;
    CHECK(bridge.micro(features(), s, {money_scale}, {0}, {.2}, s.available).status ==
          Status::overflow);
    wrong = native;
    wrong.sigma_realized = std::numeric_limits<double>::quiet_NaN();
    CHECK(!bridge.macro(wrong, in, contract().year, config(), {105}));
    wrong = native;
    wrong.discrepancy = std::numeric_limits<double>::infinity();
    CHECK(!bridge.macro(wrong, in, contract().year, config(), {105}));
}
void invariance() {
    const auto original = config();
    for (double money : {.01, 1.0, 100.0, 1e6})
        for (double quantity : {.01, 1.0, 100.0})
            for (double rho : {0.0, .001, 1.0, 1e6}) {
                const auto c = rescale_config(original, {money, quantity});
                CHECK(c);
                GuardedM5<> base(original), scaled(c.value);
                kinetic_hjb::KineticState state{.rho_lob = rho,
                                                .trace_sigma_lob = 2,
                                                .macro_volatility = .1,
                                                .timestamp_ns = 100};
                CHECK(base.update(state, {100}) == kinetic_hjb::UpdateResult::published);
                state.rho_lob *= quantity * quantity / money;
                state.macro_volatility *= money / quantity;
                CHECK(scaled.update(state, {100}) == kinetic_hjb::UpdateResult::published);
                for (double elapsed : {0.0, 1.234, 5.0, 10.0}) {
                    const auto a = base.rate(13, elapsed, {100});
                    const auto b = scaled.rate(13 * quantity, elapsed, {100});
                    CHECK(a && b);
                    CHECK(near(b.value.optimal_rate, a.value.optimal_rate * quantity));
                    CHECK(near(b.value.metadata.eta_kin,
                               a.value.metadata.eta_kin * money / quantity / quantity));
                    CHECK(near(b.value.riccati_coefficient,
                               a.value.riccati_coefficient * money / quantity / quantity));
                }
            }
}
void native_chain() {
    kinetic::pde::PdeParameters parameters{};
    parameters.dx = 1;
    parameters.viscosity = 0;
    kinetic::pipeline::KineticPipeline<32> m2(parameters);
    for (std::uint64_t id = 1; id <= 2; ++id) {
        kinetic::contract::CanonicalRecord r{};
        r.event_type = kinetic::contract::EventType::Add;
        r.side = id == 1 ? kinetic::contract::Side::Bid : kinetic::contract::Side::Ask;
        r.order_id = id;
        r.instrument_id = 1;
        r.feed_sequence = id;
        r.price_ticks = id == 1 ? -1 : 1;
        r.size_lots = id == 1 ? 5 : 3;
        r.kinetic_sequence = id;
        r.flags = kinetic::contract::FlagPriceRelative;
        CHECK(m2.processEvent(1, r, id * 100).status == kinetic::pipeline::ProcessStatus::Applied);
    }
    kinetic::pipeline::DensityPipelineConfig density_config{};
    const auto result = m2.evaluateDensity(density_config);
    CHECK(result.applied());
    std::array<double, 256> economic_density{};
    const auto density = convert_density(m2.density().rho, economic_density, {10'000}, {100}, 1);
    CHECK(density && near(density.value.asset_mass, 800, 1e-6));
    CHECK(near(density.value.integrated_asset_mass, 800, 1e-6));
    auto c = contract();
    c.maximum_age = {1'000'000};
    NativeDimensionBridge bridge(c);
    macro_scale_bridge::EngineConfig macro_config{};
    macro_config.tau_min_ms = macro_config.tau_max_ms = 128;
    macro_config.trading_seconds_per_year = c.year.value;
    auto m3 = std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>(macro_config);
    constexpr std::size_t count = macro_scale_bridge::kWarmupTicks + 100;
    std::vector<double> prices;
    prices.reserve(count);
    MacroInput last{};
    macro_scale_bridge::MacroSignal output{};
    for (std::size_t i = 0; i < count; ++i) {
        const double x = static_cast<double>(i);
        const auto mid =
            from_currency(100 * std::exp(.001 * std::sin(x * .017) + .0001 * std::cos(x * .037)));
        CHECK(mid);
        prices.push_back(currency(mid.value));
        Stamp s{
            {1, 1, 1},      i + 1, {1'000'000'000 + i * 1'000'000}, {1'000'000'005 + i * 1'000'000},
            Quality::valid, i == 0};
        const auto in = bridge.micro(m2.features(), s, mid.value, {0}, {.2}, s.available);
        CHECK(in);
        last = in.value;
        output = m3->on_tick(last.state);
        CHECK(output.status == (i + 1 < macro_scale_bridge::kWarmupTicks
                                    ? macro_scale_bridge::EngineStatus::NOT_READY
                                    : macro_scale_bridge::EngineStatus::READY));
    }
    long double sum{};
    for (std::size_t i = count - 128; i < count; ++i) {
        const long double r = std::log(static_cast<long double>(prices[i])) -
                              std::log(static_cast<long double>(prices[i - 1]));
        sum += r * r;
    }
    const double expected = std::sqrt(c.year.value * static_cast<double>(sum) / .128);
    CHECK(near(output.sigma_realized, expected, 1e-8));
    const auto converted = bridge.macro(output, last, {m3->config().trading_seconds_per_year},
                                        config(), last.basis.available);
    CHECK(converted &&
          near(converted.value.macro_volatility,
               currency(last.spot) * std::sqrt(static_cast<double>(sum) / .128), 1e-8));
    DimensionedM5<> m5(c, config());
    CHECK(m5.update(output, last, c.year, last.basis.available));
    const auto rate = m5.rate(13, 0, last.basis.available);
    CHECK(rate && rate.value.optimal_rate > 0);
    CHECK(near(rate.value.metadata.eta_kin, converted.friction.eta.used));
    CHECK(m5.rate(13, 0, {last.basis.exchange.value + 1001}).status == Status::stale);
}
void verified_window() {
    const auto c = contract();
    const auto cfg = config();
    NativeDimensionBridge bridge(c);
    Observation quote{stamp(), {99'990'000}, {100'010'000}, {500}, {300}};
    CHECK(bridge.micro_quote(features(), quote, {0}, {.2}, {105}));
    auto bad_quote = quote;
    bad_quote.ask_size = {0};
    CHECK(bridge.micro_quote(features(), bad_quote, {0}, {.2}, {105}).status ==
          Status::unavailable);
    bad_quote = quote;
    bad_quote.ask = {99'980'000};
    CHECK(bridge.micro_quote(features(), bad_quote, {0}, {.2}, {105}).status == Status::invalid);
    bad_quote = quote;
    bad_quote.ask.value += 1;
    CHECK(bridge.micro_quote(features(), bad_quote, {0}, {.2}, {105}).status ==
          Status::unsupported);
    const auto in = input(bridge);
    const auto native = signal();
    VarianceWindowEvidence evidence{1, {0}, {100}, 2, .04 * 1e-7 / c.year.value};
    const VarianceWindowPolicy policy{{100}, 2, 1e-8};
    DimensionedM5<> m5(c, cfg);
    const auto good = m5.update_verified(native, in, c.year, evidence, policy, {105});
    CHECK(good && good.window && good.conversion && m5.rate(13, 0, {105}));
    const auto too_short =
        m5.update_verified(native, in, c.year, evidence, {{101}, 2, 1e-8}, {105});
    CHECK(!too_short && too_short.window.reason == VarianceWindowReason::insufficient_span);
    CHECK(m5.rate(13, 0, {105}).status == Status::unavailable);
    DimensionedM5<> another(c, cfg);
    auto wrong = evidence;
    wrong.end = {99};
    CHECK(another.update_verified(native, in, c.year, wrong, policy, {105}).status ==
          Status::incompatible);
    wrong = evidence;
    wrong.squared_log_returns *= 100;
    CHECK(another.update_verified(native, in, c.year, wrong, policy, {105}).window.reason ==
          VarianceWindowReason::inconsistent_sigma);
    CHECK(another.rate(13, 0, {105}).status == Status::unavailable);
    wrong = evidence;
    wrong.return_count = 1;
    CHECK(another.update_verified(native, in, c.year, wrong, policy, {105}).window.reason ==
          VarianceWindowReason::insufficient_returns);
    CHECK(another.update_verified(native, in, {c.year.value * 4}, evidence, policy, {105}).status ==
          Status::incompatible);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string group(argv[1]);
        if (group == "boundary")
            boundary();
        else if (group == "invariance")
            invariance();
        else if (group == "native")
            native_chain();
        else if (group == "window")
            verified_window();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
