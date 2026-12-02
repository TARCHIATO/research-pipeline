#include "kinetic/pde/OperatorSplitSolver.h"
#include "kinetic/pipeline/KineticPipeline.h"

#include <cassert>
#include <cmath>
#include <limits>

static kinetic::contract::CanonicalRecord record(
    std::uint64_t sequence, kinetic::contract::EventType type,
    std::uint64_t order_id, std::uint64_t size) {
    kinetic::contract::CanonicalRecord value{};
    value.kinetic_sequence = sequence;
    value.feed_sequence = sequence;
    value.instrument_id = 42U;
    value.event_type = type;
    value.side = kinetic::contract::Side::Bid;
    value.order_id = order_id;
    value.price_ticks = 0;
    value.size_lots = size;
    return value;
}

int main() {
    kinetic::pde::PdeParameters parameters{};
    parameters.dx = 1.0F;
    parameters.viscosity = 0.0F;
    kinetic::pipeline::KineticPipeline<8U> pipeline(parameters);

    auto result = pipeline.processEvent(
        7U, record(1U, kinetic::contract::EventType::Add, 10U, 8U));
    assert(result.status == kinetic::pipeline::ProcessStatus::Applied);
    assert(pipeline.shadow().quantity(10U) == 8U);
    assert(pipeline.grid().massAt(0) == 8.0F);
    assert(pipeline.features().bid_depth == 8.0F);
    assert(pipeline.features().ask_depth == 0.0F);

    result = pipeline.processEvent(
        7U, record(1U, kinetic::contract::EventType::Add, 10U, 8U));
    assert(result.status == kinetic::pipeline::ProcessStatus::Duplicate);
    assert(pipeline.shadow().quantity(10U) == 8U);

    result = pipeline.processEvent(
        7U, record(3U, kinetic::contract::EventType::Execute, 10U, 2U));
    assert(result.status == kinetic::pipeline::ProcessStatus::Gap);
    assert(pipeline.resyncRequired());
    assert(pipeline.shadow().quantity(10U) == 8U);

    result = pipeline.processEvent(
        7U, record(4U, kinetic::contract::EventType::Execute, 10U, 2U));
    assert(result.status == kinetic::pipeline::ProcessStatus::ResyncRequired);
    pipeline.seedAfterSnapshot(7U, 4U);
    result = pipeline.processEvent(
        7U, record(5U, kinetic::contract::EventType::Execute, 10U, 2U));
    assert(result.status == kinetic::pipeline::ProcessStatus::Applied);
    assert(pipeline.shadow().quantity(10U) == 6U);
    assert(pipeline.grid().massAt(0) == 6.0F);
    assert(pipeline.features().bid_depth == 6.0F);

    pipeline.evaluateDensity(4.0F);
    assert(pipeline.density().rho[128U] > 0.0F);

    kinetic::pipeline::DensityPipelineConfig conservative{};
    conservative.mode =
        kinetic::pipeline::DensityMode::ConservativeReference;
    auto density_result = pipeline.evaluateDensity(conservative);
    assert(density_result.applied());
    assert(density_result.evaluation.valid());
    assert(density_result.evaluation.massConserved(1.0e-3, 1.0e-6));
    const auto reference_density = pipeline.density().rho;

    conservative.mode = kinetic::pipeline::DensityMode::ConservativePrepared;
    conservative.oracle_policy =
        kinetic::pipeline::DensityOraclePolicy::Enforce;
    conservative.parity_budget =
        {2.0e-5, 2.0e-5, 1.0e-12, 1.0e-3, 1.0e-2};
    density_result = pipeline.evaluateDensity(conservative);
    assert(density_result.applied());
    assert(density_result.preparation.valid());
    assert(density_result.oracle_executed);
    assert(density_result.oracle_evaluation.valid());
    assert(density_result.parity.accepted);
    for (std::size_t index = 0U; index < reference_density.size(); ++index) {
        assert(std::fabs(pipeline.density().rho[index] -
                         reference_density[index]) <= 2.0e-5F);
    }

    const auto committed_density = pipeline.density().rho;
    conservative.smoothing_length_ticks =
        std::numeric_limits<float>::quiet_NaN();
    density_result = pipeline.evaluateDensity(conservative);
    assert(density_result.status ==
           kinetic::pipeline::PipelineDensityStatus::InvalidConfiguration);
    assert(pipeline.density().rho == committed_density);
    assert(pipeline.pdeState().rho == committed_density);

    kinetic::pipeline::DensityPipelineConfig invalid_oracle{};
    invalid_oracle.mode =
        kinetic::pipeline::DensityMode::ConservativeReference;
    invalid_oracle.oracle_policy =
        kinetic::pipeline::DensityOraclePolicy::Observe;
    density_result = pipeline.evaluateDensity(invalid_oracle);
    assert(density_result.status ==
           kinetic::pipeline::PipelineDensityStatus::InvalidConfiguration);

    kinetic::pde::PdeForcing forcing{};
    auto step = pipeline.advancePde(forcing, 0.0);
    assert(step.status == kinetic::pde::StepStatus::Applied);
    return 0;
}
