#include "kinetic/performance/ClockDomain.h"

#include <cassert>
#include <cstdint>

int main() {
    using namespace kinetic::performance;
    std::int64_t difference = 0;
    assert(signedTimestampDifference(110U, 100U, difference));
    assert(difference == 10);
    assert(signedTimestampDifference(100U, 110U, difference));
    assert(difference == -10);

    ClockCalibrator<8U> calibrator;
    for (std::uint64_t index = 0U; index < 8U; ++index) {
        assert(calibrator.addSample(1'000U + index * 100U,
                                    1'011U + index * 100U)
                   .accepted());
    }
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 8U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 0U;
    const auto valid = calibrator.calibrate(contract);
    assert(valid.valid());
    assert(valid.offset_ns == 11);
    assert(valid.jitter_ns == 0U);

    contract.producer_domain = ClockDomainId::Unknown;
    assert(calibrator.calibrate(contract).status ==
           ClockCalibrationStatus::UnknownDomain);

    contract.producer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 9U;
    assert(calibrator.calibrate(contract).status ==
           ClockCalibrationStatus::InsufficientSamples);

    contract.minimum_samples = 8U;
    contract.max_abs_offset_ns = 5U;
    assert(calibrator.calibrate(contract).status ==
           ClockCalibrationStatus::OffsetOutOfRange);

    ClockCalibrator<1U> bounded;
    assert(bounded.addSample(10U, 11U).accepted());
    assert(bounded.addSample(20U, 21U).status ==
           ClockCalibrationStatus::Capacity);
    return 0;
}
