#include "kinetic/features/DecayedOfi.h"

#include <cassert>
#include <cmath>
#include <limits>

int main() {
  using namespace kinetic::features;
  DecayedOfiConfig config{};
  config.half_life_ns = 100U;
  config.max_abs_ofi_lots = 10.0;
  const auto plan = DecayedOfiAccumulator::buildPlan(config, 7U);
  assert(plan.valid());

  DecayedOfiAccumulator accumulator{};
  auto result = accumulator.observe(1.0, 10U);
  assert(result.status == DecayedOfiStatus::NoActivePlan);
  assert(accumulator.activate(plan, 1'000U).activated());

  result = accumulator.observe(8.0, 1'000U);
  assert(result.applied());
  assert(result.current_value == 8.0);
  result = accumulator.advance(1'100U);
  assert(result.applied());
  assert(std::fabs(result.decay_factor - 0.5) < 1.0e-12);
  assert(std::fabs(result.current_value - 4.0) < 1.0e-12);

  result = accumulator.observe(8.0, 1'100U);
  assert(result.applied());
  assert(result.clipped);
  assert(result.current_value == 10.0);

  const double committed = accumulator.value();
  result = accumulator.observe(1.0, 1'099U);
  assert(result.status == DecayedOfiStatus::TimeRegression);
  assert(accumulator.value() == committed);
  assert(accumulator.lastTimestampNs() == 1'100U);

  result =
      accumulator.observe(std::numeric_limits<double>::quiet_NaN(), 1'200U);
  assert(result.status == DecayedOfiStatus::NonFiniteDelta);
  assert(accumulator.value() == committed);

  const auto stale = DecayedOfiAccumulator::buildPlan(config, 6U);
  auto activation = accumulator.activate(stale, 1'200U);
  assert(activation.status == DecayedOfiActivationStatus::StaleGeneration);
  assert(accumulator.value() == committed);

  const auto rotated = DecayedOfiAccumulator::buildPlan(config, 8U);
  activation = accumulator.activate(rotated, 1'200U);
  assert(activation.activated());
  assert(accumulator.value() == 0.0);
  assert(accumulator.activeGeneration() == 8U);

  config.half_life_ns = 0U;
  assert(!DecayedOfiAccumulator::buildPlan(config, 9U).valid());
  return 0;
}
