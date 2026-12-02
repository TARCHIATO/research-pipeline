#include "FilteredMartingaleEngine.h"

#include <benchmark/benchmark.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace {

constexpr std::size_t kIterations = 1'000'000U;

[[nodiscard]] std::vector<macro_scale_bridge::KineticState> make_ticks() {
    const auto count = macro_scale_bridge::kWarmupTicks + kIterations;
    std::vector<macro_scale_bridge::KineticState> ticks;
    ticks.reserve(count);

    double log_price = std::log(100.0);
    std::int64_t timestamp_ns{};
    for (std::size_t index = 0U; index < count; ++index) {
        const double phase = static_cast<double>(index);
        log_price += 0.00001 * std::sin(phase * 0.019) +
                     0.000004 * std::cos(phase * 0.037);
        timestamp_ns += 900'000LL +
            static_cast<std::int64_t>(index % 7U) * 17'003LL;
        ticks.push_back(macro_scale_bridge::KineticState{
            .mid_price = std::exp(log_price),
            .rho_bid = 1.4 + 0.1 * std::sin(phase * 0.013),
            .rho_ask = 1.4 + 0.1 * std::cos(phase * 0.011),
            .tr_sigma_lob = 5.0 + 40.0 *
                (0.5 + 0.5 * std::sin(phase * 0.001)),
            .implied_vol = 0.2,
            .timestamp_ns = timestamp_ns,
        });
    }
    return ticks;
}

class EngineFixture : public benchmark::Fixture {
public:
    void SetUp(const benchmark::State&) override {
        ticks_ = make_ticks();
        engine_ = std::make_unique<macro_scale_bridge::FilteredMartingaleEngine>();
        for (std::size_t index = 0U;
             index < macro_scale_bridge::kWarmupTicks;
             ++index) {
            const auto signal = engine_->on_tick(ticks_[index]);
            checksum_ += signal.discrepancy;
        }
        index_ = macro_scale_bridge::kWarmupTicks;
    }

    void TearDown(const benchmark::State&) override {
        benchmark::DoNotOptimize(checksum_);
        engine_.reset();
        ticks_.clear();
    }

protected:
    std::vector<macro_scale_bridge::KineticState> ticks_{};
    std::unique_ptr<macro_scale_bridge::FilteredMartingaleEngine> engine_{};
    std::size_t index_{};
    double checksum_{};
};

BENCHMARK_DEFINE_F(EngineFixture, OnTick)(benchmark::State& state) {
    for ([[maybe_unused]] auto iteration : state) {
        auto signal = engine_->on_tick(ticks_[index_]);
        benchmark::DoNotOptimize(signal.discrepancy);
        checksum_ += signal.discrepancy;
        ++index_;
    }

    state.SetItemsProcessed(state.iterations());
}

BENCHMARK_REGISTER_F(EngineFixture, OnTick)
    ->Iterations(static_cast<std::int64_t>(kIterations))
    ->Unit(benchmark::kNanosecond);

class QueueFixture : public benchmark::Fixture {
public:
    void SetUp(const benchmark::State&) override {
        queue_ = std::make_unique<macro_scale_bridge::KineticStateQueue>();
        payload_.mid_price = 100.0;
        payload_.timestamp_ns = 1;
    }

    void TearDown(const benchmark::State&) override {
        queue_.reset();
    }

protected:
    std::unique_ptr<macro_scale_bridge::KineticStateQueue> queue_{};
    macro_scale_bridge::KineticState payload_{};
    macro_scale_bridge::KineticState output_{};
};

BENCHMARK_DEFINE_F(QueueFixture, PushPop)(benchmark::State& state) {
    for ([[maybe_unused]] auto iteration : state) {
        const bool pushed = queue_->try_push(payload_);
        const bool popped = queue_->try_pop(output_);
        if (!pushed || !popped) {
            state.SkipWithError("unexpected SPSC queue state");
            break;
        }
        benchmark::DoNotOptimize(output_.timestamp_ns);
    }

    state.SetItemsProcessed(state.iterations());
}

BENCHMARK_REGISTER_F(QueueFixture, PushPop)
    ->Iterations(static_cast<std::int64_t>(kIterations))
    ->Unit(benchmark::kNanosecond);

}  // namespace

BENCHMARK_MAIN();
