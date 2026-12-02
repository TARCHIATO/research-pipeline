#include "kinetic/pipeline/KineticPipeline.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>

namespace {

using Pipeline = kinetic::pipeline::KineticPipeline<16U>;

kinetic::contract::CanonicalRecord
order(const std::uint64_t sequence, const std::uint64_t order_id,
      const std::uint64_t quantity, const kinetic::contract::Side side,
      const kinetic::contract::EventType type =
          kinetic::contract::EventType::Add) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = type;
  record.side = side;
  record.order_id = order_id;
  record.price_ticks = side == kinetic::contract::Side::Bid ? 0 : 1;
  record.size_lots = quantity;
  return record;
}

kinetic::snapshot::SnapshotData snapshot() noexcept {
  kinetic::snapshot::SnapshotData value{};
  value.session_id = 7U;
  value.snapshot_sequence = 100U;
  value.source_commit_sequence = 100U;
  value.origin_tick = -128;
  value.rho.fill(0.25F);
  return value;
}

bool near(const float left, const float right) noexcept {
  return std::fabs(left - right) <= 1.0e-6F;
}

} // namespace

int main() {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);

  kinetic::features::DecayedOfiConfig config{};
  config.half_life_ns = 100U;
  config.max_abs_ofi_lots = 1'000.0;
  const auto plan = Pipeline::buildOfiDecayPlan(config, 1U);
  assert(plan.valid());
  assert(pipeline.activateOfiDecayPlan(plan, 1'000U).activated());
  assert(pipeline.activeOfiPlanGeneration() == 1U);

  assert(pipeline
             .processEvent(
                 7U, order(1U, 10U, 10U, kinetic::contract::Side::Bid), 1'000U)
             .status == kinetic::pipeline::ProcessStatus::Applied);
  assert(near(pipeline.features().ofi, 10.0F));

  const std::uint64_t revision_before = pipeline.grid().revision();
  assert(pipeline
             .processEvent(7U, order(2U, 11U, 4U, kinetic::contract::Side::Ask),
                           999U)
             .status == kinetic::pipeline::ProcessStatus::TimeRegression);
  assert(pipeline.shadow().activeCount() == 1U);
  assert(pipeline.grid().revision() == revision_before);
  assert(near(pipeline.features().ofi, 10.0F));

  assert(pipeline
             .processEvent(7U, order(2U, 11U, 4U, kinetic::contract::Side::Ask),
                           1'100U)
             .status == kinetic::pipeline::ProcessStatus::Applied);
  assert(near(pipeline.features().ofi, 1.0F));
  assert(near(pipeline.features(1'200U).ofi, 0.5F));
  assert(!pipeline.features(1'199U).valid);

  assert(pipeline
             .processEvent(7U, order(3U, 12U, 1U, kinetic::contract::Side::Bid))
             .status == kinetic::pipeline::ProcessStatus::TimestampRequired);
  assert(pipeline.shadow().quantity(12U) == 0U);

  const auto stale = pipeline.activateOfiDecayPlan(plan, 1'200U);
  assert(stale.status ==
         kinetic::features::DecayedOfiActivationStatus::StaleGeneration);
  const auto invalid = Pipeline::buildOfiDecayPlan(config, 0U);
  assert(!pipeline.activateOfiDecayPlan(invalid, 1'200U).activated());

  const std::array seed_records{
      order(1U, 500U, 8U, kinetic::contract::Side::Bid),
      order(1U, 501U, 4U, kinetic::contract::Side::Ask),
  };
  assert(pipeline.restoreFromSnapshot(snapshot(), seed_records, 1'300U));
  const auto restored = pipeline.features();
  assert(restored.ofi_stationary);
  assert(restored.ofi_plan_generation == 1U);
  assert(restored.ofi_timestamp_ns == 1'300U);
  assert(near(restored.bid_depth, 8.0F));
  assert(near(restored.ask_depth, 4.0F));
  assert(near(restored.ofi, 0.0F));

  assert(!pipeline.restoreFromSnapshot(snapshot(), seed_records));
  assert(pipeline.shadow().quantity(500U) == 8U);
  assert(!pipeline.restoreFromSnapshot(snapshot(), seed_records, 1'299U));
  assert(pipeline.shadow().quantity(500U) == 8U);

  assert(pipeline
             .processEvent(7U,
                           order(101U, 500U, 3U, kinetic::contract::Side::Bid,
                                 kinetic::contract::EventType::Execute),
                           1'400U)
             .status == kinetic::pipeline::ProcessStatus::Applied);
  assert(near(pipeline.features().ofi, -3.0F));
  assert(pipeline.shadow().quantity(500U) == 5U);

  const auto &counters = pipeline.featureTelemetry().counters;
  assert(counters.plan_activation_attempts == 3U);
  assert(counters.plan_activations == 1U);
  assert(counters.invalid_plan_activations == 1U);
  assert(counters.stale_plan_activations == 1U);
  assert(counters.timed_event_checks == 4U);
  assert(counters.event_time_regressions == 1U);
  assert(counters.untimed_event_rejections == 1U);
  assert(counters.idle_decay_checks == 2U);
  assert(counters.idle_decay_rejections == 1U);
  assert(counters.snapshot_restore_attempts == 3U);
  assert(counters.snapshot_restores == 1U);
  assert(counters.snapshot_restore_rejections == 2U);
  assert(counters.snapshot_time_regressions == 1U);
  return 0;
}
