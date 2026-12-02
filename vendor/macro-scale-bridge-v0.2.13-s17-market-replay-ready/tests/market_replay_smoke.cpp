#include "MarketReplay.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

namespace {

[[nodiscard]] std::string generate_replay() {
    std::ostringstream replay;
    replay << std::setprecision(17)
           << "timestamp_ns,mid_price,rho_bid,rho_ask,tr_sigma_lob,implied_vol\n";

    double log_price = std::log(100.0);
    std::int64_t timestamp_ns{};
    const auto rows = 2U * macro_scale_bridge::kWarmupTicks + 129U;
    for (std::size_t index = 0U; index < rows; ++index) {
        const double phase = static_cast<double>(index);
        const double return_phase =
            static_cast<double>(index % macro_scale_bridge::kMicroWindow);
        const double return_scale =
            1.0 + 4.0 * std::pow(std::sin(return_phase * 0.11), 2.0);
        log_price += return_scale *
            (0.00008 * std::sin(return_phase * 0.71) +
             0.00003 * std::cos(return_phase * 0.37));
        timestamp_ns += 1'000'000LL;
        const double price = index == 100U ? -1.0 : std::exp(log_price);
        replay << timestamp_ns << ',' << price << ','
               << 1.4 + 0.2 * std::sin(phase * 0.013) << ','
               << 1.3 + 0.2 * std::cos(phase * 0.017) << ','
               << 50.0 << ',' << 0.2 << '\n';
    }
    return replay.str();
}

}  // namespace

int main() {
    std::istringstream replay{generate_replay()};
    macro_scale_bridge::replay::ReplayConfig config{};
    config.robust_sample_stride = macro_scale_bridge::kMicroWindow;

    const auto report =
        macro_scale_bridge::replay::run_market_replay(replay, config);
    if (!report.qualified ||
        report.rows != 2U * macro_scale_bridge::kWarmupTicks + 129U ||
        report.rejected_ticks != 1U || report.parity_failures != 0U ||
        report.ready_ticks == 0U || report.robust_samples == 0U ||
        !std::isfinite(report.worst_robust_relative_error)) {
        std::cerr << "market replay qualification smoke test failed"
                  << ", qualified=" << report.qualified
                  << ", rows=" << report.rows
                  << ", rejected=" << report.rejected_ticks
                  << ", parity_failures=" << report.parity_failures
                  << ", ready=" << report.ready_ticks
                  << ", robust_samples=" << report.robust_samples
                  << ", worst_relative_error="
                  << report.worst_robust_relative_error << '\n';
        return EXIT_FAILURE;
    }

    try {
        std::istringstream malformed{"wrong,header\n"};
        static_cast<void>(
            macro_scale_bridge::replay::run_market_replay(malformed));
    } catch (const macro_scale_bridge::replay::ReplayError&) {
        std::cout << "FMD market replay qualification smoke test: OK"
                  << ", samples=" << report.robust_samples
                  << ", worst_relative_error="
                  << report.worst_robust_relative_error << '\n';
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "unexpected replay exception: " << error.what() << '\n';
        return EXIT_FAILURE;
    }

    std::cerr << "malformed replay header was accepted\n";
    return EXIT_FAILURE;
}
