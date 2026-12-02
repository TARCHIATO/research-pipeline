#include "kinetic/performance/ClockCalibrationReport.h"

#include <cassert>

namespace {

kinetic::performance::ClockCalibrationContract contract() {
    kinetic::performance::ClockCalibrationContract result{};
    result.producer_domain =
        kinetic::performance::ClockDomainId::Monotonic;
    result.consumer_domain =
        kinetic::performance::ClockDomainId::Monotonic;
    result.minimum_samples = 4U;
    result.max_abs_offset_ns = 100U;
    result.max_jitter_ns = 0U;
    return result;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockCalibrationTrace<8U> good;
    for (std::uint64_t sequence = 1U; sequence <= 4U; ++sequence) {
        assert(good.add({sequence, 1'000U + sequence,
                         1'012U + sequence})
                   .accepted());
    }
    const auto accepted = makeClockCalibrationReport(good, contract());
    assert(accepted.accepted);
    assert(accepted.sequence_gaps == 0U);
    assert(accepted.producer_regressions == 0U);
    assert(accepted.consumer_regressions == 0U);
    assert(accepted.calibration.offset_ns == 12);
    assert(accepted.trace_checksum != 0U);

    ClockCalibrationTrace<8U> gap;
    assert(gap.add({1U, 1'000U, 1'012U}).accepted());
    assert(gap.add({3U, 1'002U, 1'014U}).accepted());
    assert(gap.add({4U, 1'003U, 1'015U}).accepted());
    assert(gap.add({5U, 1'004U, 1'016U}).accepted());
    const auto rejected_gap = makeClockCalibrationReport(gap, contract());
    assert(!rejected_gap.accepted);
    assert(rejected_gap.sequence_gaps == 1U);

    ClockCalibrationTrace<8U> regression;
    assert(regression.add({1U, 1'000U, 1'012U}).accepted());
    assert(regression.add({2U, 1'002U, 1'014U}).accepted());
    assert(regression.add({3U, 1'001U, 1'013U}).accepted());
    assert(regression.add({4U, 1'004U, 1'016U}).accepted());
    const auto rejected_regression =
        makeClockCalibrationReport(regression, contract());
    assert(!rejected_regression.accepted);
    assert(rejected_regression.producer_regressions == 1U);
    return 0;
}
