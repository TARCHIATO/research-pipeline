#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

#include "core/LobEngine.h"
#include "utils/Rdtsc.h"

namespace {

using Clock = std::chrono::steady_clock;

struct Summary {
    std::size_t samples = 0;
    double mean_ns = 0.0;
    double p99_ns = 0.0;
    double p99_9_ns = 0.0;
    double max_ns = 0.0;
    double throughput = 0.0;
};

Summary summarize(std::vector<uint64_t>& cycles, double elapsed_seconds) {
    Summary result{};
    result.samples = cycles.size();
    if (cycles.empty()) return result;

    std::vector<double> ns;
    ns.reserve(cycles.size());
    for (uint64_t value : cycles) ns.push_back(util::RdtscClock::cycles_to_ns(value));
    std::sort(ns.begin(), ns.end());

    result.mean_ns = std::accumulate(ns.begin(), ns.end(), 0.0) / ns.size();
    const auto percentile = [&](double q) {
        const std::size_t index = static_cast<std::size_t>(q * (ns.size() - 1));
        return ns[index];
    };
    result.p99_ns = percentile(0.99);
    result.p99_9_ns = percentile(0.999);
    result.max_ns = ns.back();
    result.throughput = elapsed_seconds > 0.0
        ? static_cast<double>(cycles.size()) / elapsed_seconds : 0.0;
    return result;
}

template <typename Prepare, typename Operation, typename Cleanup>
Summary measure(const std::string& name, std::size_t iterations,
                std::size_t warmup, Prepare&& prepare,
                Operation&& operation, Cleanup&& cleanup) {
    for (std::size_t i = 0; i < warmup; ++i) {
        prepare(i, false);
        operation(i, false);
        cleanup(i, false);
    }

    std::vector<uint64_t> samples;
    samples.reserve(iterations);
    const auto wall_start = Clock::now();
    for (std::size_t i = 0; i < iterations; ++i) {
        const uint64_t start = util::RdtscClock::start();
        operation(i, true);
        samples.push_back(util::RdtscClock::stop() - start);
        cleanup(i, true);
    }
    const double elapsed = std::chrono::duration<double>(Clock::now() - wall_start).count();
    Summary result = summarize(samples, elapsed);

    std::cout << std::left << std::setw(24) << name
              << std::right << std::setw(9) << result.samples
              << std::setw(14) << std::fixed << std::setprecision(1) << result.mean_ns
              << std::setw(14) << result.p99_ns
              << std::setw(14) << result.p99_9_ns
              << std::setw(14) << result.max_ns
              << std::setw(16) << std::fixed << std::setprecision(0) << result.throughput
              << "\n";
    return result;
}

constexpr std::size_t DEFAULT_ITERATIONS = 20'000;
constexpr std::size_t DEFAULT_WARMUP = 2'000;

void run_add_existing(std::size_t iterations, std::size_t warmup) {
    LobEngine engine(100'000, 1u << 20, nullptr);
    const char ticker[8] = {'A','A','P','L',' ',' ',' ',' '};
    engine.on_add_order(1, 'B', 100, ticker, 150'000);
    measure("add_existing_level", iterations, warmup,
        [&](std::size_t i, bool) {
            engine.on_order_delete(2 + i);
        },
        [&](std::size_t i, bool) {
            const uint64_t id = 2 + i;
            engine.on_add_order(id, 'B', 100, ticker, 150'000);
        },
        [&](std::size_t i, bool) { engine.on_order_delete(2 + i); });
}

void run_cancel(std::size_t iterations, std::size_t warmup) {
    LobEngine engine(100'000, 1u << 20, nullptr);
    const char ticker[8] = {'M','S','F','T',' ',' ',' ',' '};
    engine.on_add_order(1, 'B', 100, ticker, 330'000);
    measure("cancel_partial", iterations, warmup,
        [&](std::size_t i, bool) {
            engine.on_add_order(2 + i, 'B', 100, ticker, 330'000);
        },
        [&](std::size_t i, bool) {
            const uint64_t id = 2 + i;
            engine.on_order_cancel(id, 50);
        },
        [&](std::size_t i, bool) { engine.on_order_delete(2 + i); });
}

void run_execute(std::size_t iterations, std::size_t warmup) {
    LobEngine engine(100'000, 1u << 20, nullptr);
    const char ticker[8] = {'N','V','D','A',' ',' ',' ',' '};
    engine.on_add_order(1, 'B', 100, ticker, 875'000);
    measure("execute_partial", iterations, warmup,
        [&](std::size_t i, bool) {
            engine.on_add_order(2 + i, 'B', 100, ticker, 875'000);
        },
        [&](std::size_t i, bool) {
            const uint64_t id = 2 + i;
            engine.on_order_executed(id, 50);
        },
        [&](std::size_t i, bool) { engine.on_order_delete(2 + i); });
}

void run_replace(std::size_t iterations, std::size_t warmup) {
    LobEngine engine(100'000, 1u << 20, nullptr);
    const char ticker[8] = {'T','S','L','A',' ',' ',' ',' '};
    engine.on_add_order(1, 'B', 100, ticker, 240'000);
    measure("replace_order", iterations, warmup,
        [&](std::size_t i, bool) {
            engine.on_add_order(2 + i, 'B', 100, ticker, 240'000);
        },
        [&](std::size_t i, bool) {
            const uint64_t old_id = 2 + i;
            const uint64_t new_id = old_id + iterations + 2;
            engine.on_order_replace(old_id, new_id, 100, 240'100);
        },
        [&](std::size_t i, bool) {
            engine.on_order_delete(2 + i + iterations + 2);
        });
}

void run_new_levels(std::size_t iterations, std::size_t warmup) {
    LobEngine engine(100'000, 1u << 20, nullptr);
    const char ticker[8] = {'A','M','D',' ',' ',' ',' ',' '};
    engine.reserve_price_levels(ticker, iterations);
    std::vector<uint64_t> order_ids;
    order_ids.reserve(iterations);

    measure("add_new_price_level", iterations, warmup,
        [&](std::size_t, bool) {},
        [&](std::size_t i, bool measured) {
            const uint64_t id = 2 + i;
            // Increasing asks append at the end of the sorted ladder, while still exercising the new-level allocation/insertion path
            engine.on_add_order(id, 'S', 100, ticker, 100'000 + static_cast<uint32_t>(i));
            if (measured) order_ids.push_back(id);
        },
        [&](std::size_t i, bool measured) {
            if (!measured) engine.on_order_delete(2 + i);
        });

    for (uint64_t id : order_ids) engine.on_order_delete(id);
    std::cout << "  memory_after_new_levels=" << engine.memory_footprint_bytes()
              << " bytes, active_order_capacity=" << engine.active_order_capacity() << "\n";
}

}

int main(int argc, char** argv) {
    const std::size_t iterations = argc > 1 ? std::stoull(argv[1]) : DEFAULT_ITERATIONS;
    const std::size_t warmup = argc > 2 ? std::stoull(argv[2]) : DEFAULT_WARMUP;
    if (iterations == 0) {
        std::cerr << "iterations must be greater than zero\n";
        return EXIT_FAILURE;
    }

    std::cout << "PERFORMANCE BENCHMARK (book path, publication disabled)\n"
              << "Order size: " << LobEngine::order_size_bytes() << " bytes\n"
              << "iterations=" << iterations << " warmup=" << warmup << "\n"
              << std::left << std::setw(24) << "scenario"
              << std::right << std::setw(9) << "samples"
              << std::setw(14) << "mean_ns"
              << std::setw(14) << "p99_ns"
              << std::setw(14) << "p99.9_ns"
              << std::setw(14) << "max_ns"
              << std::setw(16) << "ops_per_sec" << "\n";

    LobEngine memory_probe(1'000'000, 1u << 20, nullptr);
    std::cout << "baseline_engine_memory=" << memory_probe.memory_footprint_bytes()
              << " bytes (pool + direct order index, no active price levels)\n";

    run_add_existing(iterations, warmup);
    run_cancel(iterations, warmup);
    run_execute(iterations, warmup);
    run_replace(iterations, warmup);
    run_new_levels(iterations, warmup);
    return EXIT_SUCCESS;
}
