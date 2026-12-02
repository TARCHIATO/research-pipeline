#include "kinetic/pipeline/DensityEvaluationScheduler.h"

#include <cassert>
#include <cstdint>
#include <limits>

int main() {
  using namespace kinetic::pipeline;

  DensityEvaluationScheduler scheduler({3U, 100U, 20U});
  assert(scheduler.valid());
  assert(scheduler.decision(0U).disposition ==
         DensityScheduleDisposition::InvalidRevision);

  assert(scheduler.observeAppliedRevision(10U, 1'000U));
  assert(!scheduler.observeAppliedRevision(10U, 1'000U));
  auto decision = scheduler.decision(1'000U);
  assert(decision.due());
  assert(decision.trigger == DensityScheduleTrigger::Initial);
  assert(decision.pending_events == 1U);
  assert(!scheduler.markEvaluated(9U, 1'000U));
  assert(scheduler.markEvaluated(10U, 1'000U));
  assert(scheduler.decision(1'001U).disposition ==
         DensityScheduleDisposition::Clean);

  assert(scheduler.observeAppliedRevision(11U, 1'005U));
  decision = scheduler.decision(1'019U);
  assert(decision.disposition == DensityScheduleDisposition::Throttled);
  decision = scheduler.decision(1'020U);
  assert(decision.disposition == DensityScheduleDisposition::Waiting);
  assert(scheduler.observeAppliedRevision(12U, 1'021U));
  assert(scheduler.observeAppliedRevision(13U, 1'022U));
  decision = scheduler.decision(1'022U);
  assert(decision.due());
  assert(decision.trigger == DensityScheduleTrigger::EventCount);
  assert(scheduler.markEvaluated(13U, 1'022U));

  assert(scheduler.observeAppliedRevision(14U, 1'050U));
  assert(scheduler.decision(1'121U).disposition ==
         DensityScheduleDisposition::Waiting);
  decision = scheduler.decision(1'122U);
  assert(decision.due());
  assert(decision.trigger == DensityScheduleTrigger::ElapsedTime);

  assert(scheduler.reset(20U, 2'000U, true));
  decision = scheduler.decision(2'000U);
  assert(decision.due());
  assert(decision.trigger == DensityScheduleTrigger::Initial);
  assert(scheduler.markEvaluated(20U, 2'000U));
  assert(scheduler.reset(21U, 2'100U, false));
  assert(scheduler.decision(2'100U).disposition ==
         DensityScheduleDisposition::Clean);

  DensityEvaluationScheduler event_only({1U, 0U, 50U});
  assert(event_only.valid());
  assert(event_only.reset(30U, 3'000U, true));
  assert(event_only.decision(3'000U).due());
  assert(event_only.markEvaluated(30U, 3'000U));
  assert(event_only.observeAppliedRevision(31U, 3'001U));
  assert(event_only.decision(3'049U).disposition ==
         DensityScheduleDisposition::Throttled);
  assert(event_only.decision(3'050U).trigger ==
         DensityScheduleTrigger::EventCount);

  auto regression = event_only.decision(3'049U);
  assert(regression.disposition == DensityScheduleDisposition::TimeRegression);
  assert(regression.time_regressions == 1U);
  regression = event_only.decision(3'049U);
  assert(regression.time_regressions == 1U);
  assert(!event_only.reset(31U, 3'048U, true));
  assert(event_only.timeRegressionCount() == 2U);
  assert(event_only.decision(3'050U).trigger ==
         DensityScheduleTrigger::EventCount);

  DensityEvaluationScheduler saturating(
      {1U, 100U, std::numeric_limits<std::uint64_t>::max()});
  assert(!saturating.valid());
  DensityEvaluationScheduler invalid({0U, 0U, 0U});
  assert(!invalid.valid());
  assert(invalid.decision(0U).disposition ==
         DensityScheduleDisposition::InvalidConfiguration);
  return 0;
}
