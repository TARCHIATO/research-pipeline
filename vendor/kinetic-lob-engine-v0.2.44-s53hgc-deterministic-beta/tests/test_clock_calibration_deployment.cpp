#include "kinetic/performance/ClockCalibrationDeployment.h"

#include <cassert>

namespace {

kinetic::performance::ClockCalibrationContract makeContract() {
    kinetic::performance::ClockCalibrationContract contract{};
    contract.producer_domain =
        kinetic::performance::ClockDomainId::Monotonic;
    contract.consumer_domain =
        kinetic::performance::ClockDomainId::Monotonic;
    contract.minimum_samples = 4U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 0U;
    return contract;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockCalibrationTrace<8U> trace;
    for (std::uint64_t sequence = 1U; sequence <= 4U; ++sequence) {
        assert(trace.add({sequence, 1'000U + sequence,
                          1'012U + sequence})
                   .accepted());
    }
    const auto deployment = buildDeploymentCalibration(
        trace, makeContract(), 5'000U, 10'000U);
    assert(deployment.valid());
    assert(deployment.profile.offset_ns == 12);
    assert(validateClockProfile(deployment.profile, 9'999U) ==
           ClockProfileStatus::Valid);

    ClockCalibrationTrace<8U> gap;
    assert(gap.add({1U, 1'000U, 1'012U}).accepted());
    assert(gap.add({3U, 1'002U, 1'014U}).accepted());
    assert(gap.add({4U, 1'003U, 1'015U}).accepted());
    assert(gap.add({5U, 1'004U, 1'016U}).accepted());
    const auto rejected =
        buildDeploymentCalibration(gap, makeContract(), 5'000U, 0U);
    assert(!rejected.valid());
    assert(rejected.status == ClockDeploymentStatus::TraceQualityRejected);
    return 0;
}
