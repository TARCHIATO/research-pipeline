#include "FilteredMartingaleEngine.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace {

using Config = macro_scale_bridge::EngineConfig;
using Mutator = void (*)(Config&);

struct InvalidCase final {
    std::string_view name;
    Mutator mutate;
};

void zero_c0(Config& value) { value.c0 = 0.0; }
void infinite_c0(Config& value) {
    value.c0 = std::numeric_limits<double>::infinity();
}
void zero_tau_min(Config& value) { value.tau_min_ms = 0.0; }
void inverted_tau_range(Config& value) {
    value.tau_max_ms = value.tau_min_ms - 1.0;
}
void nan_tau_max(Config& value) {
    value.tau_max_ms = std::numeric_limits<double>::quiet_NaN();
}
void zero_tau_epsilon(Config& value) { value.tau_denominator_epsilon = 0.0; }
void zero_variance_floor(Config& value) { value.micro_variance_floor = 0.0; }
void nan_noise_base(Config& value) {
    value.noise_base = std::numeric_limits<double>::quiet_NaN();
}
void negative_directional_threshold(Config& value) {
    value.directional_threshold = -1.0;
}
void negative_volatility_threshold(Config& value) {
    value.volatility_threshold = -1.0;
}
void zero_trading_year(Config& value) { value.trading_seconds_per_year = 0.0; }
void zero_reset_gap(Config& value) { value.reset_gap_ns = 0; }

[[nodiscard]] bool rejects(const InvalidCase& test_case) {
    Config config{};
    test_case.mutate(config);
    try {
        auto engine =
            std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>(
                config);
        static_cast<void>(engine);
    } catch (const std::invalid_argument&) {
        return true;
    } catch (...) {
        std::cerr << "unexpected exception for " << test_case.name << '\n';
        return false;
    }
    std::cerr << "configuration accepted unexpectedly: " << test_case.name
              << '\n';
    return false;
}

}  // namespace

int main() {
    constexpr std::array<InvalidCase, 12U> invalid_cases{{
        {"c0 == 0", zero_c0},
        {"c0 infinite", infinite_c0},
        {"tau_min == 0", zero_tau_min},
        {"tau_max < tau_min", inverted_tau_range},
        {"tau_max NaN", nan_tau_max},
        {"tau epsilon == 0", zero_tau_epsilon},
        {"variance floor == 0", zero_variance_floor},
        {"noise_base NaN", nan_noise_base},
        {"directional threshold < 0", negative_directional_threshold},
        {"volatility threshold < 0", negative_volatility_threshold},
        {"trading year == 0", zero_trading_year},
        {"reset gap == 0", zero_reset_gap},
    }};

    for (const auto& test_case : invalid_cases) {
        if (!rejects(test_case)) {
            return EXIT_FAILURE;
        }
    }

    Config boundary_config{};
    boundary_config.directional_threshold = 0.0;
    boundary_config.volatility_threshold = 0.0;
    auto valid_engine =
        std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>(
            boundary_config);
    if (valid_engine->config().directional_threshold != 0.0 ||
        valid_engine->config().volatility_threshold != 0.0) {
        std::cerr << "valid zero-threshold configuration was not preserved\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD configuration validation smoke test: OK\n";
    return EXIT_SUCCESS;
}
