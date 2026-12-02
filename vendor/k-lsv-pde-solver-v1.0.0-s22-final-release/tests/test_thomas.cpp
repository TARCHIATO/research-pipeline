#include "klsv/ThomasSolver.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <gtest/gtest.h>

namespace {

TEST(ThomasSolver, RecoversManufacturedSolution) {
    constexpr std::size_t count = 8U;
    std::array<double, count> lower{};
    std::array<double, count> diagonal{};
    std::array<double, count> upper{};
    std::array<double, count> exact{};
    std::array<double, count> rhs{};
    std::array<double, count> modified_upper{};
    std::array<double, count> inverse_pivot{};
    std::array<double, count> solution{};

    for (std::size_t i = 0U; i < count; ++i) {
        lower[i] = i == 0U ? 0.0 : -0.7;
        diagonal[i] = 3.0 + 0.1 * static_cast<double>(i);
        upper[i] = i + 1U == count ? 0.0 : -0.4;
        exact[i] = std::sin(0.3 * static_cast<double>(i)) + 0.2;
    }
    for (std::size_t i = 0U; i < count; ++i) {
        rhs[i] = diagonal[i] * exact[i];
        if (i > 0U) {
            rhs[i] += lower[i] * exact[i - 1U];
        }
        if (i + 1U < count) {
            rhs[i] += upper[i] * exact[i + 1U];
        }
    }

    ASSERT_TRUE(
        klsv::ThomasSolver::factorize(lower, diagonal, upper, modified_upper, inverse_pivot));
    ASSERT_TRUE(
        klsv::ThomasSolver::solve_factored(lower, modified_upper, inverse_pivot, rhs, solution));
    double error = 0.0;
    double scale = 1.0;
    for (std::size_t i = 0U; i < count; ++i) {
        error = std::max(error, std::abs(solution[i] - exact[i]));
        scale = std::max(scale, std::abs(exact[i]));
    }
    EXPECT_LE(error / scale, 1.0e-12);
}

TEST(ThomasSolver, RejectsSingularFirstPivot) {
    const std::array lower{0.0, 1.0};
    const std::array diagonal{0.0, 2.0};
    const std::array upper{1.0, 0.0};
    std::array<double, 2U> modified{};
    std::array<double, 2U> inverse{};
    EXPECT_FALSE(klsv::ThomasSolver::factorize(lower, diagonal, upper, modified, inverse));
}

TEST(ThomasSolver, RejectsMismatchedStorage) {
    const std::array lower{0.0, -1.0};
    const std::array diagonal{2.0, 2.0};
    const std::array upper{-1.0, 0.0};
    std::array<double, 1U> modified{};
    std::array<double, 2U> inverse{};
    EXPECT_FALSE(klsv::ThomasSolver::factorize(lower, diagonal, upper, modified, inverse));
}

} // namespace
