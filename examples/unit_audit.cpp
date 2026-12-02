#include "research/build.hpp"
#include "research/legacy_dimensions.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>
namespace {
using namespace research;
using namespace research::dimensional;
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::filesystem::path output(argv[1]);
        require(std::filesystem::create_directory(output), "Output directory must be new");
        std::ofstream csv(output / "boundary.csv"), window(output / "reference_window.csv"),
            report(output / "report.json");
        require(csv.good() && window.good() && report.good(), "Cannot open audit outputs");
        csv << std::setprecision(17);
        csv << "scenario,interval_ns,year_seconds,spot_micro,bid_lots,ask_lots,lot_assets,tick_"
               "micro,window_ticks,rho_price,sigma_annual_raw,sigma_abs_converted,sigma_abs_used,"
               "legacy_sigma_clamped,legacy_risk_ratio,risk_coefficient,eta_raw,eta_used,density_"
               "floored,eta_clamped,rate,observation_ns,available_ns\n";
        window << "scenario,sequence,spot_micro,observation_ns,available_ns\n";
        constexpr std::size_t count = macro_scale_bridge::kWarmupTicks + 100;
        std::vector<Price> prices;
        prices.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const double x = static_cast<double>(i);
            const auto price = from_currency(
                100 * std::exp(.001 * std::sin(x * .017) + .0001 * std::cos(x * .037)));
            require(static_cast<bool>(price), "Invalid generated price");
            prices.push_back(price.value);
        }
        for (unsigned experiment = 0; experiment < 3; ++experiment) {
            const char* name = experiment == 0   ? "millisecond"
                               : experiment == 1 ? "compressed_nanosecond"
                                                 : "changed_year";
            const std::uint64_t interval = experiment == 1 ? 1 : 1'000'000;
            const double year = experiment == 2 ? 4 * 5'896'800.0 : 5'896'800.0;
            NativeUnitContract contract{1,
                                        4,
                                        {1, 1, 1},
                                        {10'000},
                                        {100},
                                        256,
                                        {year},
                                        {1000},
                                        {1'000'000},
                                        true,
                                        StressConvention::dimensionless_diagnostic};
            NativeDimensionBridge bridge(contract);
            macro_scale_bridge::EngineConfig macro_config{};
            macro_config.tau_min_ms = macro_config.tau_max_ms =
                128.0 * static_cast<double>(interval) * 1e-6;
            macro_config.trading_seconds_per_year = year;
            auto m3 = std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>(macro_config);
            kinetic::features::FeatureSnapshot features{};
            features.bid_depth = 5;
            features.ask_depth = 3;
            features.valid = true;
            MacroInput last{};
            macro_scale_bridge::MacroSignal signal{};
            for (std::size_t i = 0; i < count; ++i) {
                const std::uint64_t time = 1'000'000'000 + i * interval;
                Stamp stamp{{1, 1, 1}, i + 1, {time}, {time + 5}, Quality::valid, i == 0};
                const auto input =
                    bridge.micro(features, stamp, prices[i], {0}, {.2}, stamp.available);
                require(static_cast<bool>(input), "Micro conversion rejected");
                last = input.value;
                signal = m3->on_tick(last.state);
                if (i >= count - 129)
                    window << name << ',' << i + 1 << ',' << prices[i].value << ',' << time << ','
                           << time + 5 << '\n';
            }
            const kinetic_hjb::EngineConfig config{.eta_0 = 2,
                                                   .alpha = .3,
                                                   .risk_aversion = .01,
                                                   .time_horizon_seconds = 10,
                                                   .terminal_penalty = .5,
                                                   .rho_min = .1,
                                                   .eta_min = .0001,
                                                   .eta_max = 100,
                                                   .max_state_age_ns = 1000};
            DimensionedM5<> m5(contract, config);
            const auto converted = m5.update(signal, last, {m3->config().trading_seconds_per_year},
                                             last.basis.available);
            require(static_cast<bool>(converted), "Macro conversion rejected");
            const auto rate = m5.rate(13, 0, last.basis.available);
            require(static_cast<bool>(rate), "HJB rate rejected");
            require(std::abs(rate.value.metadata.eta_kin - converted.friction.eta.used) <= 1e-12,
                    "Friction audit differs from native engine");
            const double legacy = std::clamp(signal.sigma_realized, .01, 2.0);
            const double ratio =
                legacy * legacy /
                (converted.value.macro_volatility * converted.value.macro_volatility);
            csv << name << ',' << interval << ',' << year << ',' << last.spot.value
                << ",5,3,100,10000,256," << converted.value.rho_lob << ',' << signal.sigma_realized
                << ',' << converted.volatility.audit.converted << ','
                << converted.volatility.audit.used << ',' << legacy << ',' << ratio << ','
                << converted.friction.risk_coefficient << ',' << converted.friction.eta.raw << ','
                << converted.friction.eta.used << ',' << converted.friction.density.bounded << ','
                << converted.friction.eta.bounded << ',' << rate.value.optimal_rate << ','
                << last.basis.exchange.value << ',' << last.basis.available.value << '\n';
        }
        report << "{\n  \"source_hash\":\"" << source_hash << "\",\n  \"build_contract_hash\":\""
               << build_contract_hash
               << "\",\n  \"dimensional_schema\":1,\n  \"experiment\":4,\n  \"scenarios\":3,\n  "
                  "\"ticks_per_scenario\":"
               << count
               << ",\n  \"selected_horizon_ticks\":128,\n  \"market_data\":false,\n  "
                  "\"strategy_profitability_test\":false\n}\n";
        csv.flush();
        window.flush();
        report.flush();
        require(csv.good() && window.good() && report.good(), "Audit output write failed");
        std::cout << "Three dimensional scenarios exported to " << output << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
