#include "kinetic/performance/ClockCalibrationProfile.h"

#include <cassert>

int main() {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 8U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 5U;

    ClockCalibrationResult calibration{};
    calibration.status = ClockCalibrationStatus::Valid;
    calibration.samples = 16U;
    calibration.offset_ns = -12;
    calibration.jitter_ns = 2U;

    const auto built = makeClockCalibrationProfile(contract, calibration,
                                                   1'000U, 2'000U);
    assert(built.valid());
    assert(validateClockProfile(built.profile, 1'500U) ==
           ClockProfileStatus::Valid);
    const auto loaded =
        loadClockCalibrationProfile(built.profile, contract, 1'500U);
    assert(loaded.valid());
    assert(loaded.calibration.offset_ns == -12);
    assert(loaded.calibration.jitter_ns == 2U);

    auto corrupted = built.profile;
    corrupted.offset_ns = -13;
    assert(validateClockProfile(corrupted, 1'500U) ==
           ClockProfileStatus::ChecksumMismatch);
    assert(validateClockProfile(built.profile, 2'001U) ==
           ClockProfileStatus::Expired);

    auto wrong_contract = contract;
    wrong_contract.consumer_domain = ClockDomainId::MonotonicRaw;
    assert(loadClockCalibrationProfile(built.profile, wrong_contract, 1'500U)
               .status == ClockProfileStatus::DomainMismatch);

    auto invalid = calibration;
    invalid.offset_ns = 101;
    assert(!makeClockCalibrationProfile(contract, invalid, 1U, 0U).valid());

    auto unknown = contract;
    unknown.producer_domain = ClockDomainId::Unknown;
    assert(!makeClockCalibrationProfile(unknown, calibration, 1U, 0U).valid());
    return 0;
}
