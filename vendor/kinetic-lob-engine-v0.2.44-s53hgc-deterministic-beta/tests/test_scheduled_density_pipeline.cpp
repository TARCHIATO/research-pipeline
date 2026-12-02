#include "kinetic/pipeline/KineticPipeline.h"

#include <cassert>
#include <cstdint>

namespace {

kinetic::contract::CanonicalRecord
addRecord(const std::uint64_t sequence, const std::int32_t price) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
  record.side = kinetic::contract::Side::Bid;
  record.order_id = sequence;
  record.price_ticks = price;
  record.size_lots = 1U + sequence;
  return record;
}

} // namespace

int main() {
  using Pipeline = kinetic::pipeline::KineticPipeline<16U>;
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters, {3U, 100U, 20U});

  kinetic::pipeline::DensityPipelineConfig config{};
  const auto plan = Pipeline::buildDensityExecutionPlan(config, 1U);
  assert(plan.valid());
  assert(pipeline.activateDensityExecutionPlan(plan, 1'000U).activated());
  assert(pipeline.densityScheduleDecision(1'000U).trigger ==
         kinetic::pipeline::DensityScheduleTrigger::Initial);
  auto scheduled = pipeline.evaluateDensityIfDue(1'000U);
  assert(scheduled.applied());
  assert(scheduled.evaluation.plan_generation == 1U);
  assert(pipeline.evaluateDensityIfDue(1'001U).status ==
         kinetic::pipeline::ScheduledDensityStatus::NotDue);

  assert(pipeline.processEvent(7U, addRecord(1U, 0), 1'005U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  assert(pipeline.evaluateDensityIfDue(1'019U).decision.disposition ==
         kinetic::pipeline::DensityScheduleDisposition::Throttled);
  assert(pipeline.processEvent(7U, addRecord(2U, 1), 1'020U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  assert(pipeline.processEvent(7U, addRecord(3U, 2), 1'021U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  scheduled = pipeline.evaluateDensityIfDue(1'021U);
  assert(scheduled.applied());
  assert(scheduled.decision.trigger ==
         kinetic::pipeline::DensityScheduleTrigger::EventCount);

  assert(pipeline.processEvent(7U, addRecord(4U, 3), 1'030U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  assert(pipeline.evaluateDensityIfDue(1'120U).status ==
         kinetic::pipeline::ScheduledDensityStatus::NotDue);
  scheduled = pipeline.evaluateDensityIfDue(1'121U);
  assert(scheduled.applied());
  assert(scheduled.decision.trigger ==
         kinetic::pipeline::DensityScheduleTrigger::ElapsedTime);

  const auto plan2 = Pipeline::buildDensityExecutionPlan(config, 2U);
  assert(pipeline.activateDensityExecutionPlan(plan2, 1'200U).activated());
  scheduled = pipeline.evaluateDensityIfDue(1'200U);
  assert(scheduled.applied());
  assert(scheduled.evaluation.plan_generation == 2U);
  assert(!scheduled.evaluation.preparation_cache_hit);

  scheduled = pipeline.evaluateDensityIfDue(1'199U);
  assert(scheduled.status == kinetic::pipeline::ScheduledDensityStatus::NotDue);
  assert(scheduled.decision.disposition ==
         kinetic::pipeline::DensityScheduleDisposition::TimeRegression);
  assert(pipeline.densityTelemetry().counters.scheduler_time_regressions == 1U);

  const auto rejected_activation =
      pipeline.activateDensityExecutionPlan(plan2, 1'198U);
  assert(rejected_activation.status ==
         kinetic::pipeline::DensityPlanActivationStatus::TimeRegression);
  assert(pipeline.activeDensityPlanGeneration() == 2U);

  const auto &counters = pipeline.densityTelemetry().counters;
  assert(counters.scheduler_observed_mutations == 4U);
  assert(counters.scheduler_checks == 8U);
  assert(counters.scheduler_due == 4U);
  assert(counters.scheduler_not_due == 4U);
  assert(counters.scheduler_evaluations_applied == 4U);
  assert(counters.scheduler_evaluations_rejected == 0U);
  assert(counters.scheduler_time_regressions == 2U);

  Pipeline no_plan(parameters, {1U, 100U, 0U});
  assert(no_plan.processEvent(9U, addRecord(1U, 0), 2'000U).status ==
         kinetic::pipeline::ProcessStatus::Applied);
  scheduled = no_plan.evaluateDensityIfDue(2'000U);
  assert(scheduled.status ==
         kinetic::pipeline::ScheduledDensityStatus::EvaluationRejected);
  assert(scheduled.evaluation.status ==
         kinetic::pipeline::PipelineDensityStatus::NoActivePlan);
  assert(no_plan.densityScheduleDecision(2'001U).due());
  return 0;
}
