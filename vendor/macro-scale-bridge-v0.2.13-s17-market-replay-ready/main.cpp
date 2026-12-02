#include "FilteredMartingaleEngine.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <numeric>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kMeasuredTicks = 1'000'000U;

[[nodiscard]] std::vector<macro_scale_bridge::KineticState> generate_ticks() {
    const auto total_ticks = macro_scale_bridge::kWarmupTicks + kMeasuredTicks;
    std::vector<macro_scale_bridge::KineticState> ticks;
    ticks.reserve(total_ticks);

    double log_price = std::log(100.0);
    std::int64_t timestamp_ns{};
    for (std::size_t index = 0U; index < total_ticks; ++index) {
        const double phase = static_cast<double>(index);
        const double regime_scale = ((index / 100'000U) & 1U) == 0U ? 1.0 : 2.5;
        const double return_value = regime_scale *
            (0.000008 * std::sin(phase * 0.017) +
             0.000005 * std::cos(phase * 0.031));
        log_price += return_value;
        timestamp_ns += 800'000LL +
            static_cast<std::int64_t>(index % 17U) * 12'503LL;

        ticks.push_back(macro_scale_bridge::KineticState{
            .mid_price = std::exp(log_price),
            .rho_bid = 1.5 + 0.3 * std::sin(phase * 0.011),
            .rho_ask = 1.5 + 0.3 * std::cos(phase * 0.013),
            .tr_sigma_lob = 3.0 + 47.0 *
                (0.5 + 0.5 * std::sin(phase * 0.0007)),
            .implied_vol = 0.20 + 0.04 * std::sin(phase * 0.0003),
            .timestamp_ns = timestamp_ns,
        });
    }
    return ticks;
}

void warm_up(
    macro_scale_bridge::FilteredMartingaleEngine& engine,
    const std::vector<macro_scale_bridge::KineticState>& ticks) {
    for (std::size_t index = 0U; index < macro_scale_bridge::kWarmupTicks; ++index) {
        [[maybe_unused]] const auto signal = engine.on_tick(ticks[index]);
    }
}

[[nodiscard]] double percentile(
    const std::vector<double>& sorted_values,
    const double probability) {
    const double scaled = probability * static_cast<double>(sorted_values.size());
    const auto rank = static_cast<std::size_t>(std::ceil(scaled));
    return sorted_values[std::max(rank, std::size_t{1U}) - 1U];
}

[[nodiscard]] std::size_t parse_perf_loops(
    const int argument_count,
    const char* const arguments[]) noexcept {
    if (argument_count != 3 ||
        std::string_view{arguments[1]} != "--perf-loops") {
        return 0U;
    }

    std::size_t loops{};
    const std::string_view value{arguments[2]};
    const auto result = std::from_chars(
        value.data(),
        value.data() + value.size(),
        loops);
    return result.ec == std::errc{} && result.ptr == value.data() + value.size()
               ? loops
               : 0U;
}

int run_perf_loop(
    macro_scale_bridge::FilteredMartingaleEngine& engine,
    const std::vector<macro_scale_bridge::KineticState>& ticks,
    const std::size_t loops) {
    const auto first_measured = macro_scale_bridge::kWarmupTicks;
    double measured_nanoseconds{};
    double checksum{};
    for (std::size_t pass = 0U; pass < loops; ++pass) {
        engine.reset_session();
        warm_up(engine, ticks);
        const auto start = Clock::now();
        for (std::size_t offset = 0U; offset < kMeasuredTicks; ++offset) {
            const auto signal = engine.on_tick(ticks[first_measured + offset]);
            checksum += signal.discrepancy + signal.sigma_realized;
        }
        const auto stop = Clock::now();
        measured_nanoseconds +=
            std::chrono::duration<double, std::nano>(stop - start).count();
    }

    const auto processed = loops * kMeasuredTicks;
    std::cout << std::fixed << std::setprecision(2)
              << "FilteredMartingaleEngine "
              << macro_scale_bridge::library_version() << '\n'
              << "perf loops: " << loops << '\n'
              << "measured ticks: " << processed << '\n'
              << "batch engine-only ns/tick: "
              << measured_nanoseconds / static_cast<double>(processed) << '\n'
              << "checksum: " << checksum << '\n';
    return EXIT_SUCCESS;
}

int run_demo(const int argc, const char* const argv[]) {
    auto ticks = generate_ticks();
    auto engine = std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>();
    if (argc != 1) {
        const auto loops = parse_perf_loops(argc, argv);
        if (loops == 0U) {
            std::cerr << "usage: fmd_benchmark [--perf-loops POSITIVE_INTEGER]\n";
            return EXIT_FAILURE;
        }
        return run_perf_loop(*engine, ticks, loops);
    }
    warm_up(*engine, ticks);

    std::vector<double> latency_ns;
    latency_ns.reserve(kMeasuredTicks);
    double checksum{};
    const auto first_measured = macro_scale_bridge::kWarmupTicks;
    for (std::size_t offset = 0U; offset < kMeasuredTicks; ++offset) {
        const auto start = Clock::now();
        const auto signal = engine->on_tick(ticks[first_measured + offset]);
        const auto stop = Clock::now();
        latency_ns.push_back(std::chrono::duration<double, std::nano>(
            stop - start).count());
        checksum += signal.discrepancy + signal.sigma_realized;
    }

    const double mean_ns = std::accumulate(
        latency_ns.begin(), latency_ns.end(), 0.0) /
        static_cast<double>(latency_ns.size());
    std::sort(latency_ns.begin(), latency_ns.end());

    engine->reset_session();
    warm_up(*engine, ticks);
    const auto batch_start = Clock::now();
    for (std::size_t offset = 0U; offset < kMeasuredTicks; ++offset) {
        const auto signal = engine->on_tick(ticks[first_measured + offset]);
        checksum += signal.mu_macro + signal.delta_sigma;
    }
    const auto batch_stop = Clock::now();
    const double batch_ns_per_tick =
        std::chrono::duration<double, std::nano>(batch_stop - batch_start).count() /
        static_cast<double>(kMeasuredTicks);

    auto queue = std::make_unique<macro_scale_bridge::KineticStateQueue>();
    macro_scale_bridge::KineticState dequeued{};
    const auto queue_start = Clock::now();
    for (std::size_t offset = 0U; offset < kMeasuredTicks; ++offset) {
        const auto& tick = ticks[first_measured + offset];
        if (!queue->try_push(tick) || !queue->try_pop(dequeued)) {
            std::cerr << "unexpected queue failure in single-thread benchmark\n";
            return EXIT_FAILURE;
        }
        checksum += dequeued.mid_price;
    }
    const auto queue_stop = Clock::now();
    const double queue_ns_per_round_trip =
        std::chrono::duration<double, std::nano>(queue_stop - queue_start).count() /
        static_cast<double>(kMeasuredTicks);

    engine->reset_session();
    const auto accepted_before_pipeline = engine->diagnostics().accepted_ticks;
    warm_up(*engine, ticks);
    std::atomic<std::uint32_t> ready_threads{};
    std::atomic<bool> start_pipeline{};
    double pipeline_checksum{};

    std::thread producer([&] {
        ready_threads.fetch_add(1U, std::memory_order_release);
        while (!start_pipeline.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (std::size_t offset = 0U; offset < kMeasuredTicks; ++offset) {
            const auto& tick = ticks[first_measured + offset];
            while (!queue->try_push(tick)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&] {
        ready_threads.fetch_add(1U, std::memory_order_release);
        while (!start_pipeline.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        macro_scale_bridge::KineticState tick{};
        for (std::size_t offset = 0U; offset < kMeasuredTicks; ++offset) {
            while (!queue->try_pop(tick)) {
                std::this_thread::yield();
            }
            const auto signal = engine->on_tick(tick);
            pipeline_checksum += signal.discrepancy + signal.sigma_realized;
        }
    });

    while (ready_threads.load(std::memory_order_acquire) != 2U) {
        std::this_thread::yield();
    }
    const auto pipeline_start = Clock::now();
    start_pipeline.store(true, std::memory_order_release);
    producer.join();
    consumer.join();
    const auto pipeline_stop = Clock::now();
    checksum += pipeline_checksum;

    const auto pipeline_diagnostics = engine->diagnostics();
    if (pipeline_diagnostics.accepted_ticks !=
        accepted_before_pipeline + macro_scale_bridge::kWarmupTicks +
            kMeasuredTicks) {
        std::cerr << "pipeline did not process every generated tick\n";
        return EXIT_FAILURE;
    }
    const double pipeline_ns_per_tick =
        std::chrono::duration<double, std::nano>(
            pipeline_stop - pipeline_start).count() /
        static_cast<double>(kMeasuredTicks);

    std::cout << std::fixed << std::setprecision(2)
              << "FilteredMartingaleEngine "
              << macro_scale_bridge::library_version() << '\n'
              << "ticks: " << kMeasuredTicks << '\n'
              << "per-call mean ns: " << mean_ns << '\n'
              << "per-call median ns: " << percentile(latency_ns, 0.50) << '\n'
              << "per-call p99 ns: " << percentile(latency_ns, 0.99) << '\n'
              << "per-call p99.9 ns: " << percentile(latency_ns, 0.999) << '\n'
              << "batch engine-only ns/tick: " << batch_ns_per_tick << '\n'
              << "SPSC push+pop ns/tick: " << queue_ns_per_round_trip << '\n'
              << "two-thread SPSC pipeline ns/tick: "
              << pipeline_ns_per_tick << '\n'
              << "pipeline queue retries: " << queue->dropped_count() << '\n'
              << "checksum: " << checksum << '\n';
    return EXIT_SUCCESS;
}

}  // namespace

int main(const int argc, const char* const argv[]) noexcept {
    try {
        return run_demo(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "fatal benchmark error: " << error.what() << '\n';
    } catch (...) {
        std::cerr << "fatal benchmark error: unknown exception\n";
    }
    return EXIT_FAILURE;
}
