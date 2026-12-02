#include "kinetic/performance/EndToEndLatencyCampaign.h"

#include <cassert>

namespace {

kinetic::contract::CanonicalRecord recordWithTimestamp(
    const std::uint64_t timestamp) {
    kinetic::contract::CanonicalRecord record{};
    record.engine_pub_ts_ns = timestamp;
    return record;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    const auto valid = observeTimestamp(recordWithTimestamp(100U), 125U);
    assert(valid.valid);
    assert(!valid.clock_regression);
    assert(valid.latency_ns == 25U);

    const auto calibrated =
        observeTimestamp(recordWithTimestamp(100U), 120U, 10);
    assert(calibrated.valid);
    assert(calibrated.latency_ns == 10U);
    std::uint64_t adjusted = 0U;
    assert(applyClockOffset(100U, -10, adjusted));
    assert(adjusted == 90U);
    assert(!applyClockOffset(0U, -1, adjusted));

    const auto missing = observeTimestamp(recordWithTimestamp(0U), 125U);
    assert(!missing.valid);
    assert(!missing.clock_regression);

    const auto regression = observeTimestamp(recordWithTimestamp(200U), 125U);
    assert(!regression.valid);
    assert(regression.clock_regression);

    LatencyCampaignConfig config{};
    config.warmup_samples = 1U;
    config.sample_capacity = 3U;
    config.budget = LatencyBudget{3U, 50U, 50U, 50U};
    EndToEndLatencyCampaign<128U> campaign(1U, config);
    campaign.observe(recordWithTimestamp(100U), 101U);
    campaign.observe(recordWithTimestamp(200U), 210U);
    campaign.observe(recordWithTimestamp(300U), 320U);
    campaign.observe(recordWithTimestamp(400U), 450U);
    auto accepted = campaign.result();
    assert(accepted.accepted);
    assert(accepted.campaign.measured_samples == 3U);

    campaign.observe(recordWithTimestamp(500U), 490U);
    const auto rejected = campaign.result();
    assert(!rejected.accepted);
    assert(rejected.invalid_timestamps == 1U);
    assert(rejected.clock_regressions == 1U);

    ClockCalibrator<8U> calibrator;
    for (std::uint64_t index = 0U; index < 8U; ++index) {
        assert(calibrator.addSample(1'000U + index, 1'010U + index)
                   .accepted());
    }
    ClockCalibrationContract clock_contract{};
    clock_contract.producer_domain = ClockDomainId::Monotonic;
    clock_contract.consumer_domain = ClockDomainId::Monotonic;
    clock_contract.minimum_samples = 8U;
    clock_contract.max_jitter_ns = 0U;
    const auto calibration = calibrator.calibrate(clock_contract);
    assert(calibration.valid());
    assert(calibration.offset_ns == 10);
    return 0;
}
