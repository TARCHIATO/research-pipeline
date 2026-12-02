#include "FilteredMartingaleEngine.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <thread>

int main() {
    using namespace macro_scale_bridge;
    constexpr std::size_t extra_ready_ticks = 10'000U;
    constexpr std::size_t tick_count = kWarmupTicks + extra_ready_ticks;

    auto queue = std::make_unique<KineticStateQueue>();
    auto engine = std::make_unique<FilteredMartingaleEngine>();
    std::atomic<bool> ordering_failure{};
    MacroSignal final_signal{};

    std::thread producer([&] {
        double log_price = std::log(100.0);
        for (std::size_t index = 0U; index < tick_count; ++index) {
            const double phase = static_cast<double>(index);
            log_price += 0.00001 * std::sin(phase * 0.017);
            const KineticState tick{
                .mid_price = std::exp(log_price),
                .rho_bid = 1.2,
                .rho_ask = 1.0,
                .tr_sigma_lob = 20.0,
                .implied_vol = 0.2,
                .timestamp_ns = static_cast<std::int64_t>(index + 1U) *
                                1'000'000LL,
            };
            while (!queue->try_push(tick)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&] {
        for (std::size_t index = 0U; index < tick_count; ++index) {
            KineticState tick{};
            while (!queue->try_pop(tick)) {
                std::this_thread::yield();
            }
            const auto expected_timestamp =
                static_cast<std::int64_t>(index + 1U) * 1'000'000LL;
            if (tick.timestamp_ns != expected_timestamp) {
                ordering_failure.store(true, std::memory_order_relaxed);
            }
            final_signal = engine->on_tick(tick);
        }
    });

    producer.join();
    consumer.join();

    KineticState trailing{};
    const auto diagnostics = engine->diagnostics();
    if (ordering_failure.load(std::memory_order_relaxed) ||
        queue->try_pop(trailing) || diagnostics.accepted_ticks != tick_count ||
        diagnostics.rejected_ticks != 0U ||
        final_signal.status != EngineStatus::READY) {
        std::cerr << "SPSC-to-engine pipeline validation failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD SPSC-to-engine pipeline smoke test: OK (retries="
              << queue->dropped_count() << ")\n";
    return EXIT_SUCCESS;
}
