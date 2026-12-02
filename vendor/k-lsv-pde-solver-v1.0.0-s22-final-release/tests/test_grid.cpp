#include "klsv/Grid2D.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

#include <gtest/gtest.h>

namespace {

TEST(AxisGrid, AnchorsEvenSizedSpotGridExactly) {
    const klsv::AxisGrid grid(200U, 100.0, 400.0);
    EXPECT_EQ(grid[0U], 0.0);
    EXPECT_EQ(grid[grid.anchor_index()], 100.0);
    EXPECT_EQ(grid[grid.size() - 1U], 400.0);
    for (std::size_t i = 1U; i < grid.size(); ++i) {
        EXPECT_GT(grid[i], grid[i - 1U]);
    }
}

TEST(AxisGrid, AnchorsVarianceExactly) {
    const klsv::AxisGrid grid(100U, 0.04, 1.0);
    EXPECT_EQ(grid[grid.anchor_index()], 0.04);
    EXPECT_EQ(grid[grid.size() - 1U], 1.0);
}

TEST(AxisGrid, SupportsZeroBoundaryAnchor) {
    const klsv::AxisGrid grid(100U, 0.0, 1.0);
    EXPECT_EQ(grid.anchor_index(), 0U);
    EXPECT_DOUBLE_EQ(grid[0U], 0.0);
    EXPECT_DOUBLE_EQ(grid[grid.size() - 1U], 1.0);
    EXPECT_LT(grid[1U] - grid[0U], 0.5 / static_cast<double>(grid.size() - 1U));
    for (std::size_t i = 1U; i < grid.size(); ++i) {
        EXPECT_GT(grid[i], grid[i - 1U]);
    }
}

TEST(AxisGrid, NonUniformWeightsDifferentiateQuadratic) {
    const klsv::AxisGrid grid(101U, 100.0, 400.0);
    for (std::size_t i = 1U; i + 1U < grid.size(); ++i) {
        const auto& d1 = grid.first(i);
        const auto& d2 = grid.second(i);
        const double lower = grid[i - 1U] * grid[i - 1U];
        const double center = grid[i] * grid[i];
        const double upper = grid[i + 1U] * grid[i + 1U];
        EXPECT_NEAR(d1.lower * lower + d1.center * center + d1.upper * upper, 2.0 * grid[i],
                    2.0e-10);
        EXPECT_NEAR(d2.lower * lower + d2.center * center + d2.upper * upper, 2.0, 2.0e-10);
    }
}

TEST(Grid2D, UsesDocumentedRowMajorLayout) {
    klsv::Grid2D grid(20U, 20U, 100.0, 400.0, 0.04, 1.0);
    grid(3U, 7U) = 42.0;
    EXPECT_EQ(grid.index(3U, 7U), 67U);
    EXPECT_DOUBLE_EQ(grid.values()[67U], 42.0);
}

TEST(AxisGrid, RejectsDegenerateDomain) {
    EXPECT_THROW((klsv::AxisGrid{20U, 1.0, 1.0}), std::invalid_argument);
}

TEST(Grid2D, RejectsOverflowingStorageBeforeAllocation) {
    EXPECT_THROW(
        (klsv::Grid2D{std::numeric_limits<std::size_t>::max(), 20U, 100.0, 400.0, 0.04, 1.0}),
        std::length_error);
}

} // namespace
