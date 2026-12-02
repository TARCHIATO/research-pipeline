#include "klsv/utils/AnalyticLiquiditySurfaces.hpp"
#include "klsv/utils/TabulatedLiquiditySurface.hpp"

#include <array>
#include <limits>

#include <gtest/gtest.h>

namespace {

TEST(TabulatedLiquiditySurface, InterpolatesBilinearFunction) {
    const std::array prices{0.0, 10.0, 20.0};
    const std::array times{0.0, 1.0};
    const std::array density{0.0, 20.0, 40.0, 3.0, 23.0, 43.0};
    const klsv::utils::TabulatedLiquiditySurface surface(prices, times, density);
    EXPECT_NEAR(surface.evaluate_density(5.0, 0.5), 11.5, 1.0e-14);
}

TEST(TabulatedLiquiditySurface, ClampsCoordinatesAndSanitizesNonFiniteInput) {
    const std::array prices{0.0, 10.0};
    const std::array times{0.0, 1.0};
    const std::array density{1.0, 2.0, 3.0, 4.0};
    const klsv::utils::TabulatedLiquiditySurface surface(prices, times, density);
    EXPECT_DOUBLE_EQ(surface.evaluate_density(-1.0, 2.0), 3.0);
    EXPECT_DOUBLE_EQ(surface.evaluate_density(std::numeric_limits<double>::quiet_NaN(), 0.0), 0.0);
}

TEST(AnalyticLiquiditySurface, ZeroBaselineIsExactlyZero) {
    const klsv::utils::ZeroLiquiditySurface surface;
    EXPECT_DOUBLE_EQ(surface.evaluate_density(100.0, 0.5), 0.0);
}

TEST(TabulatedLiquiditySurface, RejectsInvalidShapeAndAxes) {
    const std::array prices{0.0, 10.0, 5.0};
    const std::array times{0.0, 1.0};
    const std::array density{1.0, 2.0, 3.0, 4.0};
    EXPECT_THROW((klsv::utils::TabulatedLiquiditySurface{prices, times, density}),
                 std::invalid_argument);
}

TEST(AnalyticLiquiditySurface, RejectsNonFiniteDomain) {
    EXPECT_THROW((klsv::utils::GaussianLiquiditySurface{100.0, 10.0, 1.0, 0.0,
                                                        std::numeric_limits<double>::infinity()}),
                 std::invalid_argument);
}

} // namespace
