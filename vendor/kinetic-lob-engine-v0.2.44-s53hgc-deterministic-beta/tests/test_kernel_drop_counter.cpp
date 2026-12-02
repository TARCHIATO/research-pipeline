#include "kinetic/signal/KernelDropCounter.h"

#include <cassert>
#include <cstdint>
#include <limits>

int main() {
  kinetic::signal::KernelDropCounter counter{};
  assert(!counter.observed());
  auto observation = counter.observe(0U);
  assert(!observation.dropped());
  assert(observation.total == 0U);

  observation = counter.observe(7U);
  assert(observation.delta == 7U);
  assert(observation.total == 7U);
  observation = counter.observe(7U);
  assert(!observation.dropped());

  counter.resetBaseline();
  assert(!counter.observed());
  assert(counter.total() == 7U);
  observation = counter.observe(3U);
  assert(observation.delta == 3U);
  assert(observation.total == 10U);

  kinetic::signal::KernelDropCounter wrapping{};
  observation =
      wrapping.observe(std::numeric_limits<std::uint32_t>::max() - 1U);
  assert(observation.delta == std::numeric_limits<std::uint32_t>::max() - 1U);
  observation = wrapping.observe(2U);
  assert(observation.delta == 4U);
  assert(observation.total ==
         static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) +
             3U);
  return 0;
}
