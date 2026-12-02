#include "kinetic/performance/LeasedEndToEndLatencyCampaign.h"

#include <cassert>

namespace {

kinetic::contract::CanonicalRecord recordAt(const std::uint64_t timestamp_ns) {
    kinetic::contract::CanonicalRecord record{};
    record.engine_pub_ts_ns = timestamp_ns;
    return record;
}

kinetic::performance::ClockCalibrationProfile makeProfile(
    const kinetic::performance::ClockCalibrationContract& contract,
    const std::uint64_t calibrated_at_ns,
    const std::uint64_t expires_at_ns) {
    using namespace kinetic::performance;
    ClockCalibrationResult calibration{};
    calibration.status = ClockCalibrationStatus::Valid;
    calibration.samples = 8U;
    calibration.offset_ns = 10;
    calibration.jitter_ns = 0U;
    const auto built = makeClockCalibrationProfile(
        contract, calibration, calibrated_at_ns, expires_at_ns);
    assert(built.valid());
    return built.profile;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 8U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 10U;
    ClockProfileLeasePolicy policy{20U, 1'000U};
    LatencyCampaignConfig config{};
    config.warmup_samples = 0U;
    config.sample_capacity = 2U;
    config.budget = LatencyBudget{2U, 50U, 50U, 50U};

    ClockProfilePublisher empty;
    LeasedEndToEndLatencyCampaign<128U> missing(1U, config, contract, policy);
    assert(!missing.refresh(empty, 100U).usable());
    assert(missing.observe(recordAt(100U), 120U).status ==
           LeasedObservationStatus::NoUsableProfile);
    assert(missing.result().lease_rejections == 1U);

    ClockProfilePublisher publisher;
    assert(publisher.tryPublish(makeProfile(contract, 100U, 200U), 100U)
               .valid());
    LeasedEndToEndLatencyCampaign<128U> campaign(1U, config, contract, policy);
    assert(campaign.refresh(publisher, 150U).usable());
    assert(campaign.observe(recordAt(150U), 170U).accepted());
    assert(campaign.observe(recordAt(160U), 180U).accepted());
    const auto accepted = campaign.result();
    assert(accepted.accepted);
    assert(accepted.latency.campaign.measured_samples == 2U);
    assert(accepted.latency.campaign.gate.p50_ns == 10U);

    assert(campaign.observe(recordAt(190U), 201U).status ==
           LeasedObservationStatus::ProfileExpired);
    const auto expired = campaign.result();
    assert(!expired.accepted);
    assert(expired.profile_expirations == 1U);
    assert(expired.refresh_due);

    ClockCalibrationContract wrong_contract = contract;
    wrong_contract.consumer_domain = ClockDomainId::MonotonicRaw;
    LeasedEndToEndLatencyCampaign<128U> mismatch(
        1U, config, wrong_contract, policy);
    const auto rejected = mismatch.refresh(publisher, 150U);
    assert(!rejected.usable());
    assert(rejected.publication.profile_status ==
           ClockProfileStatus::DomainMismatch);
    return 0;
}
