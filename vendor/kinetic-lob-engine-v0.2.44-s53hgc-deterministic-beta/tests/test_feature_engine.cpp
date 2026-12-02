#include "kinetic/features/FeatureEngine.h"

#include <cassert>
#include <cmath>

static kinetic::contract::CanonicalRecord
record(kinetic::contract::Side side, std::uint64_t id, std::uint64_t size) {
  kinetic::contract::CanonicalRecord value{};
  value.kinetic_sequence = id;
  value.feed_sequence = id;
  value.instrument_id = 42U;
  value.event_type = kinetic::contract::EventType::Add;
  value.side = side;
  value.order_id = id;
  value.size_lots = size;
  return value;
}

int main() {
  kinetic::features::FeatureEngine features{};
  kinetic::shadow::ApplyResult bid{kinetic::shadow::ApplyStatus::Applied, 1U,
                                   0U, 10U};
  kinetic::shadow::ApplyResult ask{kinetic::shadow::ApplyStatus::Applied, 2U,
                                   0U, 5U};
  features.onApplied(record(kinetic::contract::Side::Bid, 1U, 10U), bid, true);
  features.onApplied(record(kinetic::contract::Side::Ask, 2U, 5U), ask, true);
  auto snapshot = features.snapshot();
  assert(snapshot.valid);
  assert(snapshot.bid_depth == 10.0F);
  assert(snapshot.ask_depth == 5.0F);
  assert(snapshot.imbalance > 0.333F && snapshot.imbalance < 0.334F);
  assert(snapshot.ofi == 5.0F);
  assert(snapshot.ofi_mode == kinetic::features::OfiMode::Cumulative);
  assert(snapshot.ofi_horizon_count == 1U);
  assert(snapshot.ofi_horizons[0U] == snapshot.ofi);

  kinetic::shadow::ApplyResult bid_cancel{kinetic::shadow::ApplyStatus::Applied,
                                          1U, 10U, 0U};
  features.onApplied(record(kinetic::contract::Side::Bid, 1U, 10U), bid_cancel,
                     true);
  snapshot = features.snapshot();
  assert(snapshot.bid_depth == 0.0F);
  assert(snapshot.ofi > -5.1F && snapshot.ofi < -4.9F);

  features.onApplied(record(kinetic::contract::Side::Ask, 2U, 5U), ask, false);
  assert(features.snapshot().ask_depth == 5.0F);

  kinetic::features::DecayedOfiConfig config{};
  config.half_life_ns = 100U;
  config.max_abs_ofi_lots = 10.0;
  const auto plan =
      kinetic::features::DecayedOfiAccumulator::buildPlan(config, 3U);
  kinetic::features::FeatureEngine stationary{};
  assert(stationary.activateOfiDecayPlan(plan, 1'000U).activated());
  assert(stationary.onApplied(record(kinetic::contract::Side::Bid, 3U, 8U), bid,
                              true, 1'000U));
  auto stationary_snapshot = stationary.snapshot();
  assert(stationary_snapshot.ofi_stationary);
  assert(stationary_snapshot.ofi_mode ==
         kinetic::features::OfiMode::StationarySingle);
  assert(stationary_snapshot.ofi_horizon_count == 1U);
  assert(stationary_snapshot.ofi_plan_generation == 3U);
  assert(stationary_snapshot.ofi == 10.0F);
  assert(stationary_snapshot.bid_depth == 10.0F);

  assert(stationary.onApplied(record(kinetic::contract::Side::Ask, 4U, 5U), ask,
                              true, 1'100U));
  stationary_snapshot = stationary.snapshot();
  assert(stationary_snapshot.ofi == 0.0F);
  assert(stationary_snapshot.ask_depth == 5.0F);

  assert(stationary.onApplied(record(kinetic::contract::Side::Ask, 5U, 5U), ask,
                              true, 1'100U));
  stationary_snapshot = stationary.snapshot(1'200U);
  assert(stationary_snapshot.ofi < -2.49F && stationary_snapshot.ofi > -2.51F);

  const auto committed = stationary.snapshot();
  assert(!stationary.onApplied(record(kinetic::contract::Side::Bid, 6U, 1U),
                               bid, true, 1'199U));
  stationary_snapshot = stationary.snapshot();
  assert(stationary_snapshot.bid_depth == committed.bid_depth);
  assert(stationary_snapshot.ofi == committed.ofi);

  const auto rotated =
      kinetic::features::DecayedOfiAccumulator::buildPlan(config, 4U);
  assert(stationary.activateOfiDecayPlan(rotated, 1'300U).activated());
  assert(stationary.snapshot().ofi == 0.0F);
  assert(stationary.snapshot().bid_depth == committed.bid_depth);

  kinetic::features::MultiHorizonOfiConfig multi_config{};
  multi_config.half_life_ns = {100U, 200U, 400U, 0U};
  multi_config.horizon_count = 3U;
  multi_config.max_abs_ofi_lots = 100.0;
  const auto multi_plan =
      kinetic::features::MultiHorizonOfiAccumulator::buildPlan(multi_config,
                                                               5U);
  kinetic::features::FeatureEngine multi{};
  assert(multi.activateMultiHorizonOfiPlan(multi_plan, 2'000U).activated());
  assert(multi.onApplied(record(kinetic::contract::Side::Bid, 7U, 10U), bid,
                         true, 2'000U));
  auto multi_snapshot = multi.snapshot(2'400U);
  assert(multi_snapshot.valid);
  assert(multi_snapshot.ofi_stationary);
  assert(multi_snapshot.ofi_mode ==
         kinetic::features::OfiMode::StationaryMulti);
  assert(multi_snapshot.ofi_horizon_count == 3U);
  assert(multi_snapshot.ofi_plan_generation == 5U);
  assert(std::fabs(multi_snapshot.ofi_horizons[0U] - 0.625F) < 1.0e-6F);
  assert(std::fabs(multi_snapshot.ofi_horizons[1U] - 2.5F) < 1.0e-6F);
  assert(std::fabs(multi_snapshot.ofi_horizons[2U] - 5.0F) < 1.0e-6F);
  assert(multi_snapshot.ofi == multi_snapshot.ofi_horizons[0U]);
  assert(multi_snapshot.bid_depth == 10.0F);

  const auto single_after_multi =
      kinetic::features::DecayedOfiAccumulator::buildPlan(config, 6U);
  assert(multi.activateOfiDecayPlan(single_after_multi, 2'500U).activated());
  multi_snapshot = multi.snapshot();
  assert(multi_snapshot.ofi_mode ==
         kinetic::features::OfiMode::StationarySingle);
  assert(multi_snapshot.ofi_plan_generation == 6U);
  assert(multi_snapshot.ofi == 0.0F);
  assert(multi_snapshot.bid_depth == 10.0F);

  const auto stale_multi =
      kinetic::features::MultiHorizonOfiAccumulator::buildPlan(multi_config,
                                                               5U);
  assert(multi.activateMultiHorizonOfiPlan(stale_multi, 2'500U).status ==
         kinetic::features::MultiHorizonOfiActivationStatus::StaleGeneration);
  return 0;
}
