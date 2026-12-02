#pragma once

#include <array>
#include <cstddef>

namespace kinetic::pde {

template <std::size_t Width> class MassLedger final {
public:
  void begin(const std::array<float, Width> &rho,
             const double cell_width = 1.0) noexcept {
    cell_width_ = cell_width;
    initial_mass_ = integrate(rho, cell_width_);
    current_mass_ = initial_mass_;
    source_mass_ = 0.0;
    outgoing_mass_ = 0.0;
    truncation_mass_ = 0.0;
  }

  void recordSource(const double signed_mass) noexcept {
    source_mass_ += signed_mass;
  }

  void recordOutgoing(const double mass) noexcept { outgoing_mass_ += mass; }

  void recordTruncation(const double mass) noexcept {
    truncation_mass_ += mass;
  }

  void updateCurrent(const std::array<float, Width> &rho) noexcept {
    current_mass_ = integrate(rho, cell_width_);
  }

  [[nodiscard]] double initialMass() const noexcept { return initial_mass_; }
  [[nodiscard]] double currentMass() const noexcept { return current_mass_; }
  [[nodiscard]] double sourceMass() const noexcept { return source_mass_; }
  [[nodiscard]] double outgoingMass() const noexcept { return outgoing_mass_; }
  [[nodiscard]] double truncationMass() const noexcept {
    return truncation_mass_;
  }

  [[nodiscard]] double balanceError() const noexcept {
    return initial_mass_ + source_mass_ - outgoing_mass_ - current_mass_ +
           truncation_mass_;
  }

private:
  [[nodiscard]] static double integrate(const std::array<float, Width> &rho,
                                        const double cell_width) noexcept {
    double result = 0.0;
    for (const float value : rho) {
      result += static_cast<double>(value);
    }
    return result * cell_width;
  }

  double initial_mass_{0.0};
  double current_mass_{0.0};
  double source_mass_{0.0};
  double outgoing_mass_{0.0};
  double truncation_mass_{0.0};
  double cell_width_{1.0};
};

} // namespace kinetic::pde
