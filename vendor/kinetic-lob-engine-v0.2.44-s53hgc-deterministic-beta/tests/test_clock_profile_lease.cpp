#include "kinetic/performance/ClockProfileLease.h"

#include <cassert>

namespace {

kinetic::performance::ClockCalibrationProfile makeProfile(
    const std::uint64_t calibrated_at_ns,
    const std::uint64_t expires_at_ns) {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 4U;
    contract.max_abs_offset_ns = 1'000U;
    contract.max_jitter_ns = 100U;
    ClockCalibrationResult calibration{};
    calibration.status = ClockCalibrationStatus::Valid;
    calibration.samples = 8U;
    calibration.offset_ns = 10;
    calibration.jitter_ns = 5U;
    const auto built = makeClockCalibrationProfile(
        contract, calibration, calibrated_at_ns, expires_at_ns);
    assert(built.valid());
    return built.profile;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockProfilePublisher publisher;
    ClockProfileLeasePolicy policy{};
    policy.refresh_lead_ns = 100U;
    policy.max_profile_age_ns = 1'000U;
    assert(evaluateClockProfileLease(publisher, policy, 1'000U).status ==
           ClockProfileLeaseStatus::Missing);

    assert(publisher.tryPublish(makeProfile(1'000U, 2'000U), 1'000U).valid());
    const auto usable = evaluateClockProfileLease(publisher, policy, 1'500U);
    assert(usable.usable());
    assert(!usable.refreshRequired());
    assert(usable.age_ns == 500U);
    assert(usable.remaining_ns == 500U);

    const auto refresh = evaluateClockProfileLease(publisher, policy, 1'950U);
    assert(refresh.status == ClockProfileLeaseStatus::RefreshDue);
    assert(refresh.usable());
    assert(refresh.refreshRequired());
    assert(refresh.remaining_ns == 50U);
    assert(evaluateClockProfileLease(publisher, policy, 2'001U).status ==
           ClockProfileLeaseStatus::Expired);

    ClockProfilePublisher stale_publisher;
    assert(stale_publisher.tryPublish(makeProfile(1'000U, 0U), 1'000U)
               .valid());
    assert(evaluateClockProfileLease(stale_publisher, policy, 2'001U).status ==
           ClockProfileLeaseStatus::Stale);

    ClockProfilePublisher future_publisher;
    assert(future_publisher.tryPublish(makeProfile(2'000U, 3'000U), 1'000U)
               .valid());
    assert(evaluateClockProfileLease(future_publisher, policy, 1'500U).status ==
           ClockProfileLeaseStatus::ClockRegression);
    return 0;
}
