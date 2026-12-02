#include "kinetic/pipeline/KineticPipeline.h"
#include "kinetic/performance/FixedLatencyHistogram.h"
#include "kinetic/sph/VectorizedDensityEngine.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kSamples = 2000U;

kinetic::contract::CanonicalRecord makeRecord(const std::uint64_t sequence) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = sequence % 2U == 0U ? kinetic::contract::Side::Bid
                                      : kinetic::contract::Side::Ask;
    record.order_id = sequence;
    record.price_ticks = static_cast<std::int32_t>(sequence % 128U) - 64;
    record.size_lots = 1U;
    return record;
}

}  // namespace

int main() {
    kinetic::pde::PdeParameters parameters{};
    kinetic::pipeline::KineticPipeline<4096U> pipeline(parameters);
    kinetic::performance::FixedLatencyHistogram<4096U> pipeline_histogram(50U);
    volatile float sink = 0.0F;

    for (std::uint64_t sequence = 1U; sequence <= kSamples; ++sequence) {
        const auto begin = Clock::now();
        const auto result = pipeline.processEvent(7U, makeRecord(sequence));
        const auto end = Clock::now();
        pipeline_histogram.record(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
                .count()));
        sink += static_cast<float>(result.quantity_after);
    }

    kinetic::sph::VectorizedDensityEngine vectorized{};
    kinetic::sph::DensitySoA prepared{};
    kinetic::sph::DensityField field{};
    vectorized.prepare(pipeline.grid(), prepared);
    kinetic::performance::FixedLatencyHistogram<4096U> field_histogram(100U);
    for (std::size_t sample = 0U; sample < 100U; ++sample) {
        const auto begin = Clock::now();
        vectorized.evaluatePrepared(prepared, 4.0F, field);
        const auto end = Clock::now();
        field_histogram.record(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
                .count()));
        sink += field.rho[128U];
    }

    std::cout << "pipeline_p50_ns=" << pipeline_histogram.percentile(0.50)
              << " pipeline_p99_ns=" << pipeline_histogram.percentile(0.99)
              << " field_p50_ns=" << field_histogram.percentile(0.50)
              << " field_p99_ns=" << field_histogram.percentile(0.99)
              << " sink=" << sink << '\n';
    return 0;
}
