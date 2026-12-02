#include "klsv/AlignedAllocator.hpp"
#include "klsv/KLSVParams.hpp"

#include <cstdint>
#include <limits>
#include <stdexcept>

#include <gtest/gtest.h>

namespace {

klsv::KLSVParams valid_params() {
    return {.financial = {.spot = 100.0, .strike = 100.0, .maturity = 1.0, .rate = 0.03},
            .variance = {.initial_variance = 0.04,
                         .mean_reversion = 2.0,
                         .long_run_variance = 0.04,
                         .vol_of_vol = 0.3,
                         .correlation = -0.7},
            .liquidity = {.sigma0 = 1.0,
                          .epsilon = 1.0,
                          .half_width = 5.0,
                          .sigma_min = 0.25,
                          .sigma_max = 3.0},
            .grid = {}};
}

TEST(AlignedAllocator, AlignsDynamicStorageToCacheLine) {
    klsv::AlignedVector<double> values(257U, 1.0);
    const auto address = reinterpret_cast<std::uintptr_t>(values.data());
    EXPECT_EQ(address % 64U, 0U);
}

TEST(KLSVParams, AcceptsAdrDemonstrationParameters) {
    auto params = valid_params();
    EXPECT_NO_THROW(params.validate());
    EXPECT_DOUBLE_EQ(params.resolved_s_max(), 400.0);
    EXPECT_DOUBLE_EQ(params.resolved_v_max(), 1.0);
}

TEST(KLSVParams, RejectsInvalidCorrelation) {
    auto params = valid_params();
    params.variance.correlation = 1.01;
    EXPECT_THROW(params.validate(), std::invalid_argument);
}

TEST(KLSVParams, RejectsDomainThatDoesNotContainSpot) {
    auto params = valid_params();
    params.grid.s_max = 100.0;
    EXPECT_THROW(params.validate(), std::invalid_argument);
}

TEST(KLSVParams, RejectsNonFiniteOptionalDomain) {
    auto params = valid_params();
    params.grid.s_max = std::numeric_limits<double>::quiet_NaN();
    EXPECT_THROW(params.validate(), std::invalid_argument);
}

TEST(KLSVParams, RejectsTooSmallGrid) {
    auto params = valid_params();
    params.grid.v_nodes = 19U;
    EXPECT_THROW(params.validate(), std::invalid_argument);
}

TEST(KLSVParams, RejectsOverflowingGridArea) {
    auto params = valid_params();
    params.grid.s_nodes = std::numeric_limits<std::size_t>::max();
    params.grid.v_nodes = 20U;
    EXPECT_THROW(params.validate(), std::invalid_argument);
}

TEST(KLSVParams, RejectsOverflowingTimeLayerCount) {
    auto params = valid_params();
    params.grid.time_steps = std::numeric_limits<std::size_t>::max();
    EXPECT_THROW(params.validate(), std::invalid_argument);
}

} // namespace
