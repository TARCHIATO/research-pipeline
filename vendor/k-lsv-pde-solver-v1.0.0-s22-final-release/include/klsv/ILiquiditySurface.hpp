#pragma once

namespace klsv {

/** Read-only density surface supplied by the kinetic LOB module. */
class ILiquiditySurface {
  public:
    virtual ~ILiquiditySurface() = default;

    /** Returns the lowest price supported by the surface. */
    [[nodiscard]] virtual double min_price() const noexcept = 0;
    /** Returns the highest price supported by the surface. */
    [[nodiscard]] virtual double max_price() const noexcept = 0;
    /** Evaluates the LOB density at a price and calendar time. */
    [[nodiscard]] virtual double evaluate_density(double price, double time) const noexcept = 0;
};

} // namespace klsv
