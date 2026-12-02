#include "kinetic/pipeline/KineticPipeline.h"

#include <array>
#include <cassert>
#include <cstdint>

namespace {

kinetic::contract::CanonicalRecord
addRecord(const std::uint64_t sequence) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = sequence;
  record.price_ticks = static_cast<std::int32_t>(sequence) - 5;
  record.size_lots = sequence * 3U + 1U;
  return record;
}

} // namespace

int main() {
  using Pipeline = kinetic::pipeline::KineticPipeline<32U>;
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);
  for (std::uint64_t sequence = 1U; sequence <= 8U; ++sequence) {
    assert(pipeline.processEvent(7U, addRecord(sequence)).status ==
           kinetic::pipeline::ProcessStatus::Applied);
  }

  kinetic::pipeline::DensityPipelineConfig config{};
  config.oracle_policy = kinetic::pipeline::DensityOraclePolicy::Observe;
  config.oracle_sample_interval = 3U;
  config.parity_budget = {2.0e-5, 2.0e-5, 1.0e-12, 1.0e-3, 1.0e-2};
  const auto plan = Pipeline::buildDensityExecutionPlan(config, 11U);
  assert(plan.valid());
  assert(pipeline.activateDensityExecutionPlan(plan).activated());

  constexpr std::array<bool, 7U> expected{true,  false, false, true,
                                          false, false, true};
  for (std::size_t index = 0U; index < expected.size(); ++index) {
    const auto result = pipeline.evaluateActiveDensity();
    assert(result.applied());
    assert(result.oracle_sample_eligible);
    assert(result.oracle_sample_ordinal == index + 1U);
    assert(result.oracle_executed == expected[index]);
    assert(result.oracle_sample_skipped != expected[index]);
    if (result.oracle_executed) {
      assert(result.parity.accepted);
    }
  }
  const auto &counters = pipeline.densityTelemetry().counters;
  assert(counters.oracle_sampling_candidates == 7U);
  assert(counters.oracle_executions == 3U);
  assert(counters.oracle_samples_skipped == 4U);

  const auto plan2 = Pipeline::buildDensityExecutionPlan(config, 12U);
  assert(pipeline.activateDensityExecutionPlan(plan2).activated());
  const auto first_rotated = pipeline.evaluateActiveDensity();
  assert(first_rotated.oracle_sample_ordinal == 1U);
  assert(first_rotated.oracle_executed);

  config.oracle_policy = kinetic::pipeline::DensityOraclePolicy::Enforce;
  config.oracle_sample_interval = 2U;
  assert(!Pipeline::buildDensityExecutionPlan(config, 13U).valid());

  config.oracle_policy = kinetic::pipeline::DensityOraclePolicy::Observe;
  const auto direct = pipeline.evaluateDensity(config);
  assert(direct.status ==
         kinetic::pipeline::PipelineDensityStatus::InvalidConfiguration);
  return 0;
}
