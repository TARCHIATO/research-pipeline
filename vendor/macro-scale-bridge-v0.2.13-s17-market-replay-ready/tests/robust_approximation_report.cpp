#include "ReferenceStatistics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

using ReturnWindow = std::array<double, macro_scale_bridge::kMicroWindow>;
constexpr double kMaximumAcceptedRelativeError = 0.05;

[[nodiscard]] ReturnWindow clustered_returns() noexcept {
    ReturnWindow values{};
    for (std::size_t index = 0U; index < values.size(); ++index) {
        const double phase = static_cast<double>(index);
        const double scale = 1.0 + 4.0 * std::pow(std::sin(phase * 0.11), 2.0);
        values[index] = scale *
            (0.00008 * std::sin(phase * 0.71) +
             0.00003 * std::cos(phase * 0.37));
    }
    return values;
}

[[nodiscard]] ReturnWindow alternating_regimes() noexcept {
    ReturnWindow values{};
    for (std::size_t index = 0U; index < values.size(); ++index) {
        const double scale = ((index / 10U) & 1U) == 0U ? 0.5 : 4.0;
        const double sign = (index & 1U) == 0U ? 1.0 : -1.0;
        values[index] = sign * scale *
            (0.00005 + 0.000002 * static_cast<double>(index % 7U));
    }
    return values;
}

[[nodiscard]] ReturnWindow burst_returns() noexcept {
    ReturnWindow values{};
    for (std::size_t index = 0U; index < values.size(); ++index) {
        const double phase = static_cast<double>(index);
        const double burst = index % 23U == 0U ? 12.0 : 1.0;
        values[index] = burst * 0.00004 * std::sin(phase * 0.43 + 0.2);
    }
    return values;
}

struct Scenario final {
    std::string_view name;
    ReturnWindow returns;
};

}  // namespace

int main() {
    namespace reference = macro_scale_bridge::reference;
    const std::vector<Scenario> scenarios{
        {.name = "clustered", .returns = clustered_returns()},
        {.name = "alternating", .returns = alternating_regimes()},
        {.name = "bursts", .returns = burst_returns()},
    };

    double worst_relative_error{};
    std::cout << "scenario,k,bounded_se,full_window_se,relative_error\n"
              << std::scientific << std::setprecision(9);
    for (const auto& scenario : scenarios) {
        for (const auto horizon : macro_scale_bridge::kVarianceHorizons) {
            const double bounded =
                reference::bounded_heteroskedastic_standard_error(
                    scenario.returns,
                    horizon);
            const double full =
                reference::full_window_heteroskedastic_standard_error(
                    scenario.returns,
                    horizon);
            if (!std::isfinite(bounded) || !std::isfinite(full) || full <= 0.0) {
                std::cerr << "invalid robust standard error in scenario "
                          << scenario.name << " at k=" << horizon << '\n';
                return EXIT_FAILURE;
            }
            const double relative_error = std::abs(bounded - full) / full;
            worst_relative_error = std::max(worst_relative_error, relative_error);
            std::cout << scenario.name << ',' << horizon << ',' << bounded << ','
                      << full << ',' << relative_error << '\n';
        }
    }
    std::cout << "worst_relative_error," << worst_relative_error << '\n';
    if (worst_relative_error > kMaximumAcceptedRelativeError) {
        std::cerr << "robust approximation exceeds the 5% acceptance limit\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
