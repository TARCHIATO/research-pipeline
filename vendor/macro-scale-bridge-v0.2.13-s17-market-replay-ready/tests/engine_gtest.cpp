#include "FilteredMartingaleEngine.h"
#include "ReferenceStatistics.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace msb = macro_scale_bridge;
namespace reference = macro_scale_bridge::reference;

TEST(DataContract, CacheLineLayoutsAreStable) {
    EXPECT_EQ(sizeof(msb::KineticState), msb::kCacheLineBytes);
    EXPECT_EQ(sizeof(msb::MacroSignal), msb::kCacheLineBytes);
    EXPECT_EQ(alignof(msb::KineticState), msb::kCacheLineBytes);
    EXPECT_EQ(alignof(msb::MacroSignal), msb::kCacheLineBytes);
}

struct HorizonCase final {
    double trace;
    double expected_ms;
};

class AdaptiveHorizonTest : public testing::TestWithParam<HorizonCase> {};

TEST_P(AdaptiveHorizonTest, ClampsAndScales) {
    const auto parameter = GetParam();
    EXPECT_NEAR(
        reference::adaptive_horizon_ms(parameter.trace),
        parameter.expected_ms,
        1.0e-4);
}

INSTANTIATE_TEST_SUITE_P(
    Traces,
    AdaptiveHorizonTest,
    testing::Values(
        HorizonCase{.trace = 0.0, .expected_ms = 60000.0},
        HorizonCase{.trace = 10.0, .expected_ms = 500.0},
        HorizonCase{.trace = 1000.0, .expected_ms = 100.0}));

TEST(ReferenceStatistics, UsesUnbiasedVariance) {
    const std::vector<double> sample{1.0, 2.0, 3.0, 4.0};
    EXPECT_DOUBLE_EQ(reference::sample_variance(sample), 5.0 / 3.0);
}

TEST(EngineValidation, RejectsInvalidTickWithoutChangingHistory) {
    auto engine = std::make_unique<msb::FilteredMartingaleEngine>();
    const msb::KineticState valid{
        .mid_price = 100.0,
        .rho_bid = 1.0,
        .rho_ask = 1.0,
        .tr_sigma_lob = 1.0,
        .implied_vol = 0.2,
        .timestamp_ns = 1'000'000LL,
    };
    EXPECT_EQ(engine->on_tick(valid).status, msb::EngineStatus::NOT_READY);
    EXPECT_EQ(engine->history_size(), 1U);

    auto invalid = valid;
    invalid.timestamp_ns += 1'000'000LL;
    invalid.implied_vol = -0.01;
    EXPECT_EQ(engine->on_tick(invalid).status, msb::EngineStatus::INVALID_INPUT);
    EXPECT_EQ(engine->history_size(), 1U);
    EXPECT_EQ(engine->diagnostics().rejected_ticks, 1U);
}

TEST(EngineValidation, RejectsEveryNonFiniteInputField) {
    auto engine = std::make_unique<msb::FilteredMartingaleEngine>();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    msb::KineticState tick{
        .mid_price = 100.0,
        .rho_bid = 1.0,
        .rho_ask = 1.0,
        .tr_sigma_lob = 1.0,
        .implied_vol = 0.2,
        .timestamp_ns = 1'000'000LL,
    };

    tick.mid_price = nan;
    EXPECT_EQ(engine->on_tick(tick).status, msb::EngineStatus::INVALID_INPUT);
    tick.mid_price = 100.0;
    tick.rho_bid = nan;
    EXPECT_EQ(engine->on_tick(tick).status, msb::EngineStatus::INVALID_INPUT);
    tick.rho_bid = 1.0;
    tick.rho_ask = nan;
    EXPECT_EQ(engine->on_tick(tick).status, msb::EngineStatus::INVALID_INPUT);
    tick.rho_ask = 1.0;
    tick.tr_sigma_lob = nan;
    EXPECT_EQ(engine->on_tick(tick).status, msb::EngineStatus::INVALID_INPUT);
    tick.tr_sigma_lob = 1.0;
    tick.implied_vol = nan;
    EXPECT_EQ(engine->on_tick(tick).status, msb::EngineStatus::INVALID_INPUT);

    EXPECT_EQ(engine->history_size(), 0U);
    EXPECT_EQ(engine->diagnostics().rejected_ticks, 5U);
}

TEST(SpscQueue, ReportsSaturationAndPreservesFifo) {
    msb::SpscBoundedQueue<std::uint64_t, 8U> queue{};
    for (std::uint64_t value = 0U; value < 8U; ++value) {
        EXPECT_TRUE(queue.try_push(value));
    }
    EXPECT_FALSE(queue.try_push(9U));
    EXPECT_EQ(queue.dropped_count(), 1U);

    for (std::uint64_t expected = 0U; expected < 8U; ++expected) {
        std::uint64_t actual{};
        ASSERT_TRUE(queue.try_pop(actual));
        EXPECT_EQ(actual, expected);
    }
}

