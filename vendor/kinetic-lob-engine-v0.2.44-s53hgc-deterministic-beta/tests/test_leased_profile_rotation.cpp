#include "kinetic/performance/LeasedEndToEndLatencyCampaign.h"

#include <atomic>
#include <barrier>
#include <cassert>
#include <cstdint>
#include <thread>

namespace {

kinetic::performance::ClockCalibrationContract makeContract() {
    kinetic::performance::ClockCalibrationContract value{};
    value.producer_domain = kinetic::performance::ClockDomainId::Monotonic;
    value.consumer_domain = kinetic::performance::ClockDomainId::Monotonic;
    value.minimum_samples = 8U;
    value.max_abs_offset_ns = 1'000U;
    value.max_jitter_ns = 100U;
    return value;
}

kinetic::performance::ClockCalibrationProfile makeProfile(
    const std::int64_t offset_ns) {
    using namespace kinetic::performance;
    const ClockCalibrationContract expected = makeContract();
    ClockCalibrationResult calibration{};
    calibration.status = ClockCalibrationStatus::Valid;
    calibration.samples = 16U;
    calibration.offset_ns = offset_ns;
    calibration.jitter_ns = 5U;
    const auto built =
        makeClockCalibrationProfile(expected, calibration, 100U, 1'000'000U);
    assert(built.valid());
    return built.profile;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    constexpr std::uint64_t kPublications = 10'000U;
    constexpr std::uint64_t kObservations = 2'000U;
    const ClockCalibrationContract expected = makeContract();
    ClockProfilePublisher publisher;
    assert(publisher.tryPublish(makeProfile(10), 500U).valid());

    std::atomic<bool> start{false};
    std::barrier rotation_checkpoint(2);
    std::thread writer([&] {
        while (!start.load(std::memory_order_acquire)) {
        }
        std::uint64_t published = 0U;
        while (published < kPublications) {
            const std::int64_t offset = (published & 1U) == 0U ? 10 : 11;
            if (publisher.tryPublish(makeProfile(offset), 500U).valid()) {
                ++published;
                if (published == 1U || published == kPublications / 2U ||
                    published == kPublications) {
                    // Coordinate only test progress; publication itself stays concurrent.
                    rotation_checkpoint.arrive_and_wait();
                }
            }
        }
    });

    LatencyCampaignConfig config{};
    config.warmup_samples = 0U;
    config.sample_capacity = kObservations;
    config.budget = LatencyBudget{kObservations, 100U, 100U, 100U};
    ClockProfileLeasePolicy policy{100U, 10'000U};
    LeasedEndToEndLatencyCampaign<256U> campaign(
        1U, config, expected, policy);
    start.store(true, std::memory_order_release);
    std::uint64_t maximum_generation = 0U;
    std::uint64_t observation = 0U;
    std::uint64_t checkpoint_observation = kObservations;
    while (observation < kObservations) {
        if (observation != checkpoint_observation &&
            (observation == 0U || observation == kObservations / 2U ||
             observation == kObservations - 1U)) {
            rotation_checkpoint.arrive_and_wait();
            checkpoint_observation = observation;
        }
        const ClockProfileLeaseResult lease = campaign.refresh(publisher, 500U);
        if (!lease.usable()) {
            continue;
        }
        if (lease.publication.generation > maximum_generation) {
            maximum_generation = lease.publication.generation;
        }
        const std::uint64_t consumer_ts_ns = 10'000U + observation * 100U;
        const std::uint64_t adjusted_offset =
            static_cast<std::uint64_t>(lease.profile.offset_ns);
        kinetic::contract::CanonicalRecord record{};
        record.engine_pub_ts_ns =
            consumer_ts_ns - adjusted_offset - 10U;
        assert(campaign.observe(record, consumer_ts_ns).accepted());
        ++observation;
    }
    writer.join();
    const auto result = campaign.result();
    assert(result.accepted);
    assert(result.lease_rejections == 0U);
    assert(result.latency.campaign.measured_samples == kObservations);
    assert(maximum_generation > 1U);
    assert(maximum_generation == kPublications + 1U);
    assert(publisher.generation() == kPublications + 1U);

    LatencyCampaignConfig expiry_config{};
    expiry_config.warmup_samples = 0U;
    expiry_config.sample_capacity = 1U;
    expiry_config.budget = LatencyBudget{1U, 100U, 100U, 100U};
    LeasedEndToEndLatencyCampaign<256U> expiry_campaign(
        1U, expiry_config, expected, policy);
    assert(expiry_campaign.refresh(publisher, 500U).usable());
    kinetic::contract::CanonicalRecord expired_record{};
    expired_record.engine_pub_ts_ns = 999'980U;
    assert(expiry_campaign.observe(expired_record, 1'000'001U).status ==
           LeasedObservationStatus::ProfileExpired);
    assert(!expiry_campaign.result().accepted);
    return 0;
}
