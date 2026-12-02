#pragma once

#include <cstdint>
#include <limits>

namespace kinetic::signal {

struct KernelDropObservation final {
  std::uint32_t counter{};
  std::uint64_t delta{};
  std::uint64_t total{};

  [[nodiscard]] bool dropped() const noexcept { return delta != 0U; }
};

// Tracks the cumulative 32-bit SO_RXQ_OVFL value. Unsigned subtraction makes
// one kernel-counter wrap unambiguous between consecutive observations.
class KernelDropCounter final {
public:
  [[nodiscard]] KernelDropObservation
  observe(const std::uint32_t counter) noexcept {
    const std::uint32_t delta = observed_ ? counter - last_counter_ : counter;
    observed_ = true;
    last_counter_ = counter;
    const std::uint64_t room =
        std::numeric_limits<std::uint64_t>::max() - total_;
    total_ += delta > room ? room : static_cast<std::uint64_t>(delta);
    return {counter, delta, total_};
  }

  void resetBaseline() noexcept {
    last_counter_ = 0U;
    observed_ = false;
  }

  [[nodiscard]] bool observed() const noexcept { return observed_; }
  [[nodiscard]] std::uint32_t lastCounter() const noexcept {
    return last_counter_;
  }
  [[nodiscard]] std::uint64_t total() const noexcept { return total_; }

private:
  std::uint64_t total_{};
  std::uint32_t last_counter_{};
  bool observed_{false};
};

} // namespace kinetic::signal
