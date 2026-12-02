#include "kinetic_hjb/engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Summary final {
    double minimum{};
    double p50{};
    double p99{};
    double p999{};
};

Summary summarize(std::vector<double>& samples) {
    std::sort(samples.begin(), samples.end());
    const auto at = [&](double quantile) {
        const double position = quantile * static_cast<double>(samples.size() - 1);
        return samples[static_cast<std::size_t>(position)];
    };
    return Summary{samples.front(), at(0.50), at(0.99), at(0.999)};
}

void print_summary(std::string_view label, const Summary& summary) {
    std::cout << std::left << std::setw(14) << label << " min=" << std::setw(9) << summary.minimum
              << " p50=" << std::setw(9) << summary.p50 << " p99=" << std::setw(9) << summary.p99
              << " p99.9=" << summary.p999 << " ns/call\n";
}

kinetic_hjb::EngineConfig config() {
    return kinetic_hjb::EngineConfig{
        .eta_0 = 1.0,
        .alpha = 0.2,
        .risk_aversion = 1.0e-4,
        .time_horizon_seconds = 300.0,
        .terminal_penalty = 0.001,
        .rho_min = 1.0e-3,
        .eta_min = 1.0e-4,
        .eta_max = 1.0e3,
    };
}

template <typename Engine>
Summary benchmark_updates(Engine& engine, kinetic_hjb::KineticState state, std::size_t sample_count,
                          std::size_t batch_size) {
    std::vector<double> samples;
    samples.reserve(sample_count);
    for (std::size_t sample = 0; sample < sample_count; ++sample) {
        const auto begin = Clock::now();
        for (std::size_t iteration = 0; iteration < batch_size; ++iteration) {
            ++state.timestamp_ns;
            engine.update_friction(state);
        }
        const auto end = Clock::now();
        const double elapsed = std::chrono::duration<double, std::nano>(end - begin).count();
        samples.push_back(elapsed / static_cast<double>(batch_size));
    }
    return summarize(samples);
}

template <typename Engine>
Summary benchmark_queries(const Engine& engine, std::size_t sample_count, std::size_t batch_size,
                          double& checksum) {
    std::vector<double> samples;
    samples.reserve(sample_count);
    for (std::size_t sample = 0; sample < sample_count; ++sample) {
        const auto begin = Clock::now();
        for (std::size_t iteration = 0; iteration < batch_size; ++iteration) {
            checksum += engine.get_optimal_rate(10'000.0, 25.0);
        }
        const auto end = Clock::now();
        const double elapsed = std::chrono::duration<double, std::nano>(end - begin).count();
        samples.push_back(elapsed / static_cast<double>(batch_size));
    }
    return summarize(samples);
}

template <typename Engine>
Summary benchmark_evaluations(const Engine& engine, std::size_t sample_count,
                              std::size_t batch_size, double& checksum) {
    std::vector<double> samples;
    samples.reserve(sample_count);
    for (std::size_t sample = 0; sample < sample_count; ++sample) {
        const auto begin = Clock::now();
        for (std::size_t iteration = 0; iteration < batch_size; ++iteration) {
            const auto evaluation = engine.evaluate_optimal_rate(10'000.0, 25.0);
            checksum +=
                evaluation.optimal_rate + static_cast<double>(evaluation.metadata.generation);
        }
        const auto end = Clock::now();
        const double elapsed = std::chrono::duration<double, std::nano>(end - begin).count();
        samples.push_back(elapsed / static_cast<double>(batch_size));
    }
    return summarize(samples);
}

template <std::size_t NumSteps>
double run_campaign(std::string_view rk4_update_label, std::string_view exact_update_label,
                    std::string_view rk4_query_label, std::string_view exact_query_label,
                    std::size_t sample_count, std::size_t batch_size) {
    kinetic_hjb::HJBExecutionEngine<NumSteps> rk4_engine(config());
    kinetic_hjb::HJBExecutionEngine<NumSteps, kinetic_hjb::SolverMethod::exact_frozen_coefficients>
        exact_engine(config());
    const kinetic_hjb::KineticState state{
        .rho_lob = 2.0,
        .trace_sigma_lob = 0.1,
        .macro_volatility = 0.2,
        .timestamp_ns = 1,
    };

    double checksum = 0.0;
    print_summary(rk4_update_label, benchmark_updates(rk4_engine, state, sample_count, batch_size));
    print_summary(exact_update_label,
                  benchmark_updates(exact_engine, state, sample_count, batch_size));
    if constexpr (NumSteps == 64) {
        kinetic_hjb::HJBExecutionEngine<NumSteps, kinetic_hjb::SolverMethod::rk4,
                                        kinetic_hjb::UpdateCounterPolicy::enabled>
            monitored_engine(config());
        print_summary("rk4-64-counted",
                      benchmark_updates(monitored_engine, state, sample_count, batch_size));
        checksum += static_cast<double>(monitored_engine.update_counters().published);
    }
    print_summary(rk4_query_label,
                  benchmark_queries(rk4_engine, sample_count, batch_size, checksum));
    print_summary(exact_query_label,
                  benchmark_queries(exact_engine, sample_count, batch_size, checksum));
    if constexpr (NumSteps == 64) {
        print_summary("rk4-64-eval",
                      benchmark_evaluations(rk4_engine, sample_count, batch_size, checksum));
        print_summary("exact-64-eval",
                      benchmark_evaluations(exact_engine, sample_count, batch_size, checksum));
    }
    return checksum;
}

} // namespace

int main() {
    constexpr std::size_t sample_count = 2'000;
    constexpr std::size_t batch_size = 64;

    std::cout << std::fixed << std::setprecision(2);
    double checksum = 0.0;
    checksum += run_campaign<32>("rk4-32-update", "exact-32-update", "rk4-32-query",
                                 "exact-32-query", sample_count, batch_size);
    checksum += run_campaign<64>("rk4-64-update", "exact-64-update", "rk4-64-query",
                                 "exact-64-query", sample_count, batch_size);
    checksum += run_campaign<128>("rk4-128-update", "exact-128-update", "rk4-128-query",
                                  "exact-128-query", sample_count, batch_size);
    std::cout << "checksum=" << checksum << '\n';
    return checksum > 0.0 ? 0 : 1;
}
