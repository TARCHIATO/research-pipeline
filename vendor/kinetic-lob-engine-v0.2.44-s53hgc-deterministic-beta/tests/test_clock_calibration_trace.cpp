#include "kinetic/performance/ClockCalibrationTrace.h"

#include <cassert>

int main() {
    using namespace kinetic::performance;
    ClockCalibrationTrace<8U> trace;
    for (std::uint64_t index = 1U; index <= 8U; ++index) {
        assert(trace.add({index, 1'000U + index, 1'012U + index})
                   .accepted());
    }
    assert(trace.size() == 8U);
    assert(trace.samples().front().sequence == 1U);
    assert(trace.samples().back().sequence == 8U);
    assert(trace.checksum() != 0U);

    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 8U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 0U;
    const auto calibration = trace.calibrate(contract);
    assert(calibration.valid());
    assert(calibration.offset_ns == 12);

    const auto full = trace.add({9U, 1'009U, 1'021U});
    assert(full.status == ClockTraceStatus::Capacity);

    ClockCalibrationTrace<2U> invalid;
    assert(invalid.add({1U, 100U, 110U}).accepted());
    assert(invalid.add({1U, 101U, 111U}).status ==
           ClockTraceStatus::NonMonotonicSequence);
    assert(invalid.add({2U, 0U, 112U}).status ==
           ClockTraceStatus::ZeroTimestamp);
    return 0;
}
