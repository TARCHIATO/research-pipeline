#include "kinetic/pipeline/KineticPipeline.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
using Pipeline = kinetic::pipeline::KineticPipeline<512U>;
constexpr std::size_t kWarmup = 20U;
constexpr std::size_t kSamples = 300U;

kinetic::contract::CanonicalRecord addRecord(
    const std::uint64_t sequence) noexcept {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = sequence % 2U == 0U ? kinetic::contract::Side::Bid
                                      : kinetic::contract::Side::Ask;
    record.order_id = sequence;
    record.price_ticks = static_cast<std::int32_t>(sequence % 256U) - 128;
    record.size_lots = 1U + ((sequence * 17U) % 31U);
    return record;
}

template <typename Function>
std::uint64_t measureNanoseconds(Function&& function) noexcept {
    const auto started = Clock::now();
    function();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                             started)
            .count());
}

std::uint64_t quantile(
    const std::array<std::uint64_t, kSamples>& sorted,
    const double fraction) noexcept {
    const std::size_t index = static_cast<std::size_t>(
        fraction * static_cast<double>(kSamples - 1U));
    return sorted[index];
}

}  // namespace

int main() {
    kinetic::pde::PdeParameters parameters{};
    parameters.dx = 1.0F;
    Pipeline pipeline(parameters);
    for (std::uint64_t sequence = 1U; sequence <= 192U; ++sequence) {
        if (pipeline.processEvent(7U, addRecord(sequence)).status !=
            kinetic::pipeline::ProcessStatus::Applied) {
            return 1;
        }
    }

    kinetic::pipeline::DensityPipelineConfig direct_config{};
    direct_config.smoothing_length_ticks = 5.5F;
    direct_config.oracle_policy =
        kinetic::pipeline::DensityOraclePolicy::Disabled;
    auto planned_config = direct_config;
    auto oracle_config = direct_config;
    oracle_config.oracle_policy =
        kinetic::pipeline::DensityOraclePolicy::Enforce;
    oracle_config.parity_budget =
        {2.0e-5, 2.0e-5, 1.0e-12, 1.0e-3, 1.0e-2};

    const auto planned = Pipeline::buildDensityExecutionPlan(planned_config, 1U);
    const auto oracle = Pipeline::buildDensityExecutionPlan(oracle_config, 2U);
    if (!planned.valid() || !oracle.valid()) {
        return 1;
    }

    bool valid = true;
    double sink = 0.0;
    for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
        const auto result = pipeline.evaluateDensity(direct_config);
        valid = valid && result.applied();
        sink += result.evaluation.diagnostics.integrated_density;
    }

    std::array<std::uint64_t, kSamples> construction_ns{};
    std::array<std::uint64_t, kSamples> direct_ns{};
    std::array<std::uint64_t, kSamples> soa_preparation_ns{};
    std::array<std::uint64_t, kSamples> kernel_evaluation_ns{};
    std::array<std::uint64_t, kSamples> planned_ns{};
    std::array<std::uint64_t, kSamples> oracle_ns{};
    for (std::size_t sample = 0U; sample < kSamples; ++sample) {
        construction_ns[sample] = measureNanoseconds([&] {
            const auto candidate = Pipeline::buildDensityExecutionPlan(
                planned_config, static_cast<std::uint64_t>(sample) + 10U);
            valid = valid && candidate.valid();
            sink += static_cast<double>(candidate.stencil().support_radius_ticks);
        });
        direct_ns[sample] = measureNanoseconds([&] {
            const auto result = pipeline.evaluateDensity(direct_config);
            valid = valid && result.applied();
            sink += result.evaluation.diagnostics.integrated_density;
        });
    }

    kinetic::sph::VectorizedDensityEngine vectorized{};
    kinetic::sph::ConservativeDensitySoA prepared{};
    kinetic::sph::DensityField isolated_field{};
    for (std::size_t sample = 0U; sample < kSamples; ++sample) {
        soa_preparation_ns[sample] = measureNanoseconds([&] {
            const auto preparation = vectorized.prepareStencil(
                pipeline.grid(), planned.stencil(),
                planned.config().boundary_policy, prepared);
            valid = valid && preparation.valid();
            sink += preparation.diagnostics.source_mass;
        });
        kernel_evaluation_ns[sample] = measureNanoseconds([&] {
            const auto evaluation = vectorized.evaluatePreparedStencil(
                prepared, planned.stencil(), isolated_field);
            valid = valid && evaluation.valid();
            sink += evaluation.diagnostics.integrated_density;
        });
    }

    valid = valid && pipeline.activateDensityExecutionPlan(planned).activated();
    for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
        valid = valid && pipeline.evaluateActiveDensity().applied();
    }
    for (std::size_t sample = 0U; sample < kSamples; ++sample) {
        planned_ns[sample] = measureNanoseconds([&] {
            const auto result = pipeline.evaluateActiveDensity();
            valid = valid && result.applied();
            sink += result.evaluation.diagnostics.integrated_density;
        });
    }

    valid = valid && pipeline.activateDensityExecutionPlan(oracle).activated();
    for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
        const auto result = pipeline.evaluateActiveDensity();
        valid = valid && result.applied() && result.parity.accepted;
    }
    for (std::size_t sample = 0U; sample < kSamples; ++sample) {
        oracle_ns[sample] = measureNanoseconds([&] {
            const auto result = pipeline.evaluateActiveDensity();
            valid = valid && result.applied() && result.parity.accepted;
            sink += result.parity.maximum_absolute_error;
        });
    }

    std::sort(construction_ns.begin(), construction_ns.end());
    std::sort(direct_ns.begin(), direct_ns.end());
    std::sort(soa_preparation_ns.begin(), soa_preparation_ns.end());
    std::sort(kernel_evaluation_ns.begin(), kernel_evaluation_ns.end());
    std::sort(planned_ns.begin(), planned_ns.end());
    std::sort(oracle_ns.begin(), oracle_ns.end());
    std::cout << "density_plan_gate=" << (valid ? "pass" : "fail")
              << " backend="
              << (kinetic::sph::VectorizedDensityEngine::backend() ==
                          kinetic::sph::DensityBackend::Avx512
                      ? "avx512"
                      : "scalar-fallback")
              << " construction_p50_ns=" << quantile(construction_ns, 0.50)
              << " construction_p99_ns=" << quantile(construction_ns, 0.99)
              << " direct_p50_ns=" << quantile(direct_ns, 0.50)
              << " direct_p99_ns=" << quantile(direct_ns, 0.99)
              << " soa_prepare_p50_ns="
              << quantile(soa_preparation_ns, 0.50)
              << " soa_prepare_p99_ns="
              << quantile(soa_preparation_ns, 0.99)
              << " kernel_p50_ns=" << quantile(kernel_evaluation_ns, 0.50)
              << " kernel_p99_ns=" << quantile(kernel_evaluation_ns, 0.99)
              << " planned_p50_ns=" << quantile(planned_ns, 0.50)
              << " planned_p99_ns=" << quantile(planned_ns, 0.99)
              << " planned_p999_ns=" << quantile(planned_ns, 0.999)
              << " oracle_p50_ns=" << quantile(oracle_ns, 0.50)
              << " oracle_p99_ns=" << quantile(oracle_ns, 0.99)
              << " oracle_p999_ns=" << quantile(oracle_ns, 0.999)
              << " sink=" << sink << '\n';
    return valid ? 0 : 1;
}
