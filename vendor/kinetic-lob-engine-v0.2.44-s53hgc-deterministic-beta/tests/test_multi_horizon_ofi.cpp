#include "kinetic/features/MultiHorizonOfi.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>

namespace {

bool near(const double left, const double right) noexcept {
  return std::fabs(left - right) <= 1.0e-12;
}

} // namespace

int main() {
  using kinetic::features::MultiHorizonOfiAccumulator;
  using kinetic::features::MultiHorizonOfiActivationStatus;
  using kinetic::features::MultiHorizonOfiConfig;
  using kinetic::features::MultiHorizonOfiPlanStatus;
  using kinetic::features::MultiHorizonOfiStatus;

  MultiHorizonOfiConfig config{};
  config.half_life_ns = {100U, 200U, 400U, 800U};
  config.horizon_count = 4U;
  config.max_abs_ofi_lots = 10.0;
  const auto plan = MultiHorizonOfiAccumulator::buildPlan(config, 1U);
  assert(plan.valid());

  MultiHorizonOfiAccumulator accumulator{};
  assert(accumulator.activate(plan, 1'000U).activated());
  assert(accumulator.horizonCount() == 4U);
  auto result = accumulator.observe(8.0, 1'000U);
  assert(result.applied());
  for (const double value : result.values) {
    assert(near(value, 8.0));
  }

  result = accumulator.advance(1'400U);
  assert(result.applied());
  assert(result.elapsed_ns == 400U);
  assert(near(result.values[0U], 0.5));
  assert(near(result.values[1U], 2.0));
  assert(near(result.values[2U], 4.0));
  assert(near(result.values[3U], 4.0 * std::sqrt(2.0)));

  const auto committed = accumulator.values();
  result = accumulator.observe(1.0, 1'399U);
  assert(result.status == MultiHorizonOfiStatus::TimeRegression);
  assert(accumulator.values() == committed);
  result = accumulator.observe(std::numeric_limits<double>::infinity(), 1'500U);
  assert(result.status == MultiHorizonOfiStatus::NonFiniteDelta);
  assert(accumulator.values() == committed);

  result = accumulator.observe(100.0, 1'500U);
  assert(result.applied());
  assert(result.clipped_mask == 0x0FU);
  for (const double value : result.values) {
    assert(near(value, 10.0));
  }

  assert(accumulator.activate(plan, 1'500U).status ==
         MultiHorizonOfiActivationStatus::StaleGeneration);
  const auto plan2 = MultiHorizonOfiAccumulator::buildPlan(config, 2U);
  assert(accumulator.activate(plan2, 1'499U).status ==
         MultiHorizonOfiActivationStatus::TimeRegression);
  assert(accumulator.activeGeneration() == 1U);
  assert(accumulator.activate(plan2, 1'600U).activated());
  for (const double value : accumulator.values()) {
    assert(near(value, 0.0));
  }

  MultiHorizonOfiConfig invalid = config;
  invalid.horizon_count = 0U;
  assert(MultiHorizonOfiAccumulator::buildPlan(invalid, 3U).status() ==
         MultiHorizonOfiPlanStatus::InvalidConfiguration);
  invalid = config;
  invalid.half_life_ns[2U] = invalid.half_life_ns[1U];
  assert(!MultiHorizonOfiAccumulator::buildPlan(invalid, 3U).valid());
  invalid = config;
  invalid.half_life_ns[0U] = 0U;
  assert(!MultiHorizonOfiAccumulator::buildPlan(invalid, 3U).valid());
  assert(MultiHorizonOfiAccumulator::buildPlan(config, 0U).status() ==
         MultiHorizonOfiPlanStatus::InvalidGeneration);

  MultiHorizonOfiAccumulator empty{};
  assert(empty.observe(1.0, 1U).status == MultiHorizonOfiStatus::NoActivePlan);
  return 0;
}
