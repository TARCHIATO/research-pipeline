#include "klsv/Grid2D.hpp"
#include "klsv/LocalVolatilityTable.hpp"

#include <array>

#include <gtest/gtest.h>

namespace {

class ConstantSurface final : public klsv::ILiquiditySurface {
  public:
    explicit ConstantSurface(const double density) : density_(density) {}
    double min_price() const noexcept override {
        return 0.0;
    }
    double max_price() const noexcept override {
        return 400.0;
    }
    double evaluate_density(double, double) const noexcept override {
        return density_;
    }

  private:
    double density_{};
};

TEST(LocalVolatilityTable, ZeroDensityRecoversUnitMultiplier) {
    const klsv::AxisGrid axis(200U, 100.0, 400.0);
    const std::array times{0.0, 0.5, 1.0};
    const klsv::LiquidityParams params{1.0, 1.0, 5.0, 0.25, 3.0};
    const ConstantSurface surface(0.0);
    const klsv::LocalVolatilityTable table(axis, times, params, surface);
    for (std::size_t t = 0U; t < table.time_size(); ++t) {
        for (std::size_t i = 0U; i < table.s_size(); ++i) {
            EXPECT_DOUBLE_EQ(table(t, i), 1.0);
        }
    }
}

TEST(LocalVolatilityTable, IntegratesConstantDensityAtInteriorNode) {
    const klsv::AxisGrid axis(200U, 100.0, 400.0);
    const std::array times{0.0};
    const klsv::LiquidityParams params{1.0, 1.0, 5.0, 0.01, 3.0};
    const ConstantSurface surface(2.0);
    const klsv::LocalVolatilityTable table(axis, times, params, surface);
    EXPECT_NEAR(table(0U, axis.anchor_index()), 1.0 / 21.0, 1.0e-14);
}

TEST(LocalVolatilityTable, AppliesConfiguredClamp) {
    const klsv::AxisGrid axis(20U, 100.0, 400.0);
    const std::array times{0.0};
    const klsv::LiquidityParams params{1.0, 1.0, 5.0, 0.25, 0.75};
    const ConstantSurface surface(0.0);
    const klsv::LocalVolatilityTable table(axis, times, params, surface);
    EXPECT_DOUBLE_EQ(table(0U, axis.anchor_index()), 0.75);
}

} // namespace
