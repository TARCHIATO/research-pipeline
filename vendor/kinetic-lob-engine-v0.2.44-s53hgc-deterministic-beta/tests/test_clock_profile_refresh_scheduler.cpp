#include "kinetic/performance/ClockProfileRefreshScheduler.h"

#include <cassert>

namespace {

kinetic::performance::ClockCalibrationProfile makeProfile() {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 4U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 10U;
    ClockCalibrationResult calibration{};
    calibration.status = ClockCalibrationStatus::Valid;
    calibration.samples = 8U;
    calibration.offset_ns = 10;
    const auto built =
        makeClockCalibrationProfile(contract, calibration, 100U, 1'000U);
    assert(built.valid());
    return built.profile;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockProfileLeasePolicy lease_policy{100U, 2'000U};
    ClockProfileRefreshSchedule schedule{4U, 300U};
    ClockProfileRefreshScheduler scheduler(lease_policy, schedule);
    assert(scheduler.shouldRefresh(100U));

    ClockProfilePublisher publisher;
    assert(publisher.tryPublish(makeProfile(), 100U).valid());
    const auto lease = evaluateClockProfileLease(publisher, lease_policy, 100U);
    assert(lease.usable());
    scheduler.acceptLease(lease, 100U);
    assert(scheduler.state().profile_active);
    assert(scheduler.state().refresh_deadline_ns == 400U);
    assert(!scheduler.shouldRefresh(399U));
    assert(scheduler.shouldRefresh(400U));

    scheduler.acceptLease(lease, 100U);
    for (std::size_t event = 0U; event < 3U; ++event) {
        scheduler.onEvent();
        assert(!scheduler.shouldRefresh(100U));
    }
    scheduler.onEvent();
    assert(scheduler.shouldRefresh(100U));
    assert(scheduler.state().events_since_refresh == 4U);

    const auto near_expiry =
        evaluateClockProfileLease(publisher, lease_policy, 950U);
    assert(near_expiry.status == ClockProfileLeaseStatus::RefreshDue);
    scheduler.acceptLease(near_expiry, 950U);
    assert(scheduler.shouldRefresh(950U));

    ClockProfilePublisher empty;
    scheduler.acceptLease(
        evaluateClockProfileLease(empty, lease_policy, 100U), 100U);
    assert(!scheduler.state().profile_active);
    assert(scheduler.shouldRefresh(100U));
    return 0;
}
