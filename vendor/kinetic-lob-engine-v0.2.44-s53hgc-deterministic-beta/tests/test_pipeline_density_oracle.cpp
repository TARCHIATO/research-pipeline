#include "kinetic/pipeline/KineticPipeline.h"

#include <cassert>
#include <cstdint>

namespace {

kinetic::contract::CanonicalRecord addRecord(
    const std::uint64_t sequence,
    const std::int32_t price,
    const std::uint64_t quantity) noexcept {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = sequence % 2U == 0U ? kinetic::contract::Side::Bid
                                      : kinetic::contract::Side::Ask;
    record.order_id = sequence;
    record.price_ticks = price;
    record.size_lots = quantity;
    return record;
}

}  // namespace

int main() {
    kinetic::pde::PdeParameters parameters{};
    parameters.dx = 1.0F;
    kinetic::pipeline::KineticPipeline<512U> pipeline(parameters);

    for (std::uint64_t sequence = 1U; sequence <= 192U; ++sequence) {
        const std::int32_t price =
            static_cast<std::int32_t>(sequence % 256U) - 128;
        const std::uint64_t quantity = 1U + ((sequence * 17U) % 31U);
        assert(pipeline.processEvent(
                           7U, addRecord(sequence, price, quantity))
                   .status == kinetic::pipeline::ProcessStatus::Applied);
    }

    kinetic::pipeline::DensityPipelineConfig config{};
    config.oracle_policy = kinetic::pipeline::DensityOraclePolicy::Observe;
    config.parity_budget = {0.0, 0.0, 1.0e-12, 0.0, 0.0};
    auto result = pipeline.evaluateDensity(config);
    assert(result.applied());
    assert(result.oracle_executed);
    assert(!result.parity.accepted);
    assert(result.parity.violating_cells > 0U ||
           result.parity.integrated_density_error > 0.0 ||
           result.parity.first_moment_error > 0.0);
    assert(pipeline.densityTelemetry().counters.attempts == 1U);
    assert(pipeline.densityTelemetry().counters.applied == 1U);
    assert(pipeline.densityTelemetry().counters.oracle_executions == 1U);
    assert(pipeline.densityTelemetry().counters.oracle_observations == 1U);
    assert(pipeline.densityTelemetry().counters.oracle_parity_failures == 1U);
    assert(pipeline.densityTelemetry().last_result_sequence == 1U);
    const auto committed = pipeline.density().rho;

    assert(pipeline.processEvent(7U, addRecord(193U, 100, 37U)).status ==
           kinetic::pipeline::ProcessStatus::Applied);
    config.oracle_policy = kinetic::pipeline::DensityOraclePolicy::Enforce;
    result = pipeline.evaluateDensity(config);
    assert(result.status ==
           kinetic::pipeline::PipelineDensityStatus::ParityBudgetExceeded);
    assert(result.oracle_executed);
    assert(!result.parity.accepted);
    assert(pipeline.density().rho == committed);
    assert(pipeline.pdeState().rho == committed);
    assert(pipeline.densityTelemetry().counters.attempts == 2U);
    assert(pipeline.densityTelemetry().counters.applied == 1U);
    assert(pipeline.densityTelemetry().counters.parity_budget_exceeded == 1U);
    assert(pipeline.densityTelemetry().counters.oracle_enforcements == 1U);
    assert(pipeline.densityTelemetry().counters.oracle_parity_failures == 2U);
    assert(pipeline.densityTelemetry().last_result.status ==
           kinetic::pipeline::PipelineDensityStatus::ParityBudgetExceeded);

    config.parity_budget = {2.0e-5, 2.0e-5, 1.0e-12, 1.0e-3, 1.0e-2};
    result = pipeline.evaluateDensity(config);
    assert(result.applied());
    assert(result.parity.accepted);
    assert(pipeline.density().rho != committed);
    const auto& telemetry = pipeline.densityTelemetry();
    assert(telemetry.counters.attempts == 3U);
    assert(telemetry.counters.applied == 2U);
    assert(telemetry.counters.oracle_executions == 3U);
    assert(telemetry.counters.oracle_enforcements == 2U);
    assert(telemetry.counters.oracle_parity_failures == 2U);
    assert(telemetry.counters.active_sources_evaluated == 578U);
    assert(telemetry.counters.boundary_corrections > 0U);
    assert(telemetry.last_result_sequence == 3U);
    assert(telemetry.has_last_result);

    kinetic::pipeline::DensityPipelineConfig planned_config{};
    planned_config.oracle_policy =
        kinetic::pipeline::DensityOraclePolicy::Enforce;
    planned_config.parity_budget =
        {2.0e-5, 2.0e-5, 1.0e-12, 1.0e-3, 1.0e-2};
    const auto plan =
        kinetic::pipeline::KineticPipeline<512U>::buildDensityExecutionPlan(
            planned_config, 42U);
    assert(plan.valid());
    assert(plan.generation() == 42U);
    assert(plan.stencil().valid());

    planned_config.smoothing_length_ticks = 17.0F;
    result = pipeline.evaluateDensity(plan);
    assert(result.applied());
    assert(result.plan_generation == 42U);
    assert(result.parity.accepted);
    assert(pipeline.densityTelemetry().last_result.plan_generation == 42U);

    const auto invalid_plan =
        kinetic::pipeline::KineticPipeline<512U>::buildDensityExecutionPlan(
            planned_config, 0U);
    assert(!invalid_plan.valid());
    assert(invalid_plan.status() ==
           kinetic::pipeline::DensityPlanStatus::InvalidGeneration);
    result = pipeline.evaluateDensity(invalid_plan);
    assert(result.status ==
           kinetic::pipeline::PipelineDensityStatus::InvalidConfiguration);
    assert(pipeline.densityTelemetry().counters.attempts == 5U);

    auto activation = pipeline.activateDensityExecutionPlan(plan);
    assert(activation.activated());
    assert(activation.previous_generation == 0U);
    assert(activation.requested_generation == 42U);
    result = pipeline.evaluateActiveDensity();
    assert(result.applied());
    assert(result.plan_generation == 42U);
    assert(result.preparation_cache_hit);
    result = pipeline.evaluateActiveDensity();
    assert(result.applied());
    assert(result.preparation_cache_hit);

    const auto stale_plan =
        kinetic::pipeline::KineticPipeline<512U>::buildDensityExecutionPlan(
            plan.config(), 41U);
    assert(stale_plan.valid());
    activation = pipeline.activateDensityExecutionPlan(stale_plan);
    assert(activation.status ==
           kinetic::pipeline::DensityPlanActivationStatus::StaleGeneration);
    assert(pipeline.activeDensityPlanGeneration() == 42U);

    activation = pipeline.activateDensityExecutionPlan(invalid_plan);
    assert(activation.status ==
           kinetic::pipeline::DensityPlanActivationStatus::InvalidPlan);
    assert(pipeline.activeDensityPlanGeneration() == 42U);
    assert(pipeline.densityTelemetry().counters.plan_activation_attempts == 3U);
    assert(pipeline.densityTelemetry().counters.plan_activations == 1U);
    assert(pipeline.densityTelemetry().counters.stale_plan_activations == 1U);
    assert(pipeline.densityTelemetry().counters.invalid_plan_activations == 1U);
    assert(pipeline.densityTelemetry().counters.active_plan_evaluations == 2U);
    assert(pipeline.densityTelemetry().counters.preparation_cache_misses == 1U);
    assert(pipeline.densityTelemetry().counters.preparation_cache_hits == 2U);

    assert(pipeline.processEvent(7U, addRecord(194U, -100, 11U)).status ==
           kinetic::pipeline::ProcessStatus::Applied);
    result = pipeline.evaluateActiveDensity();
    assert(result.applied());
    assert(!result.preparation_cache_hit);
    assert(pipeline.densityTelemetry().counters.preparation_cache_misses == 2U);

    kinetic::pipeline::KineticPipeline<8U> empty_pipeline(parameters);
    result = empty_pipeline.evaluateActiveDensity();
    assert(result.status ==
           kinetic::pipeline::PipelineDensityStatus::NoActivePlan);
    assert(empty_pipeline.densityTelemetry().counters.no_active_plan == 1U);
    return 0;
}
