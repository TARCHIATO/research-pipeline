#include "kinetic/pipeline/KineticPipeline.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>

namespace {

using Pipeline = kinetic::pipeline::KineticPipeline<16U>;

kinetic::contract::CanonicalRecord
order(const std::uint64_t sequence, const std::uint64_t order_id,
      const std::uint64_t quantity,
      const kinetic::contract::Side side) noexcept {
  kinetic::contract::CanonicalRecord record{};
  record.kinetic_sequence = sequence;
  record.feed_sequence = sequence;
  record.instrument_id = 42U;
  record.event_type = kinetic::contract::EventType::Add;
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
  return std::fabs(left - right) <= 1.0e-5F;
}

} // namespace

int main() {
  kinetic::pde::PdeParameters parameters{};
  parameters.dx = 1.0F;
  Pipeline pipeline(parameters);

  kinetic::features::MultiHorizonOfiConfig config{};
  config.half_life_ns = {100U, 200U, 400U, 0U};
  config.horizon_count = 3U;
  config.max_abs_ofi_lots = 1'000.0;
  const auto plan = Pipeline::buildMultiHorizonOfiPlan(config, 1U);
  assert(plan.valid());
  assert(pipeline.activateMultiHorizonOfiPlan(plan, 1'000U).activated());
  assert(pipeline.activeOfiPlanGeneration() == 1U);

  assert(pipeline
             .processEvent(
                 7U, order(1U, 10U, 10U, kinetic::contract::Side::Bid), 1'000U)
             .status == kinetic::pipeline::ProcessStatus::Applied);
  const auto revision = pipeline.grid().revision();
  assert(pipeline
             .processEvent(7U, order(2U, 11U, 4U, kinetic::contract::Side::Ask),
                           999U)
             .status == kinetic::pipeline::ProcessStatus::TimeRegression);
  assert(pipeline.grid().revision() == revision);
  assert(pipeline.shadow().activeCount() == 1U);
  assert(pipeline
             .processEvent(7U, order(2U, 11U, 4U, kinetic::contract::Side::Ask),
                           1'100U)
             .status == kinetic::pipeline::ProcessStatus::Applied);

  auto features = pipeline.features();
  assert(features.ofi_mode == kinetic::features::OfiMode::StationaryMulti);
  assert(features.ofi_horizon_count == 3U);
  assert(near(features.ofi_horizons[0U], 1.0F));
  assert(near(features.ofi_horizons[1U],
              static_cast<float>(10.0 / std::sqrt(2.0) - 4.0)));
  assert(near(features.ofi_horizons[2U],
              static_cast<float>(10.0 * std::pow(0.5, 0.25) - 4.0)));
  assert(features.ofi == features.ofi_horizons[0U]);

  const std::array seed_records{
      order(1U, 500U, 8U, kinetic::contract::Side::Bid),
      order(1U, 501U, 4U, kinetic::contract::Side::Ask),
  };
  assert(pipeline.restoreFromSnapshot(snapshot(), seed_records, 1'300U));
  features = pipeline.features();
  assert(features.ofi_mode == kinetic::features::OfiMode::StationaryMulti);
  assert(features.ofi_plan_generation == 1U);
  assert(features.ofi_timestamp_ns == 1'300U);
  for (std::size_t index = 0U; index < features.ofi_horizon_count; ++index) {
    assert(features.ofi_horizons[index] == 0.0F);
  }
  assert(features.bid_depth == 8.0F);
  assert(features.ask_depth == 4.0F);

  kinetic::features::DecayedOfiConfig single_config{};
  single_config.half_life_ns = 100U;
  const auto single = Pipeline::buildOfiDecayPlan(single_config, 2U);
  assert(pipeline.activateOfiDecayPlan(single, 1'400U).activated());
  assert(pipeline.features().ofi_mode ==
         kinetic::features::OfiMode::StationarySingle);
  assert(pipeline.features().bid_depth == 8.0F);
  assert(pipeline.activateMultiHorizonOfiPlan(plan, 1'400U).status ==
         kinetic::features::MultiHorizonOfiActivationStatus::StaleGeneration);

  const auto &counters = pipeline.featureTelemetry().counters;
  assert(counters.plan_activation_attempts == 3U);
  assert(counters.plan_activations == 2U);
  assert(counters.stale_plan_activations == 1U);
  assert(counters.multi_plan_activation_attempts == 2U);
  assert(counters.multi_plan_activations == 1U);
  assert(counters.event_time_regressions == 1U);
  assert(counters.snapshot_restores == 1U);
  return 0;
}
