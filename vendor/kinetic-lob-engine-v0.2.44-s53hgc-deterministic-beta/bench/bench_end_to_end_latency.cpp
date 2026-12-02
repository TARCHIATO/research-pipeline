#include "kinetic/ipc/ConsumerPump.h"
#include "kinetic/performance/ClockCalibrationDeployment.h"
#include "kinetic/performance/ClockCalibrationTraceCodec.h"
#include "kinetic/performance/ClockCalibrationWireReplay.h"
#include "kinetic/performance/ClockProfilePublisher.h"
#include "kinetic/performance/ClockProfileRefreshScheduler.h"
#include "kinetic/performance/LeasedEndToEndLatencyCampaign.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <span>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kRuns = 5U;
constexpr std::uint64_t kWarmup = 500U;
constexpr std::uint64_t kSamples = 2000U;

std::uint64_t nowNs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now().time_since_epoch())
            .count());
}

kinetic::contract::CanonicalRecord makeRecord(const std::uint64_t sequence) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.engine_pub_ts_ns = nowNs();
    record.event_type = (sequence % 2U) == 1U
                            ? kinetic::contract::EventType::Add
                            : kinetic::contract::EventType::Cancel;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = (sequence + 1U) / 2U;
    record.size_lots = 1U;
    return record;
}

}  // namespace

int main() {
    using Pump = kinetic::ipc::ConsumerPump<4096U, 64U, 4096U>;
    Pump::DataQueue data{};
    Pump::ControlQueue controls{};
    kinetic::ipc::ControlBlock block{};
    kinetic::pipeline::KineticPipeline<4096U> pipeline(
        kinetic::pde::PdeParameters{});
    Pump pump(data, controls, block, pipeline, 7U);
    std::uint64_t sequence = 0U;
    volatile std::uint64_t sink = 0U;
    std::uint64_t lease_refreshes = 0U;
    std::array<kinetic::performance::LeasedEndToEndLatencyResult, kRuns>
        results{};

    kinetic::performance::ClockCalibrationTrace<32U> calibration_trace;
    for (std::size_t sample = 0U; sample < 16U; ++sample) {
        const std::uint64_t reference_ts = nowNs();
        if (!calibration_trace
                 .add({static_cast<std::uint64_t>(sample + 1U), reference_ts,
                       reference_ts})
                 .accepted()) {
            return 1;
        }
    }
    kinetic::performance::ClockCalibrationContract clock_contract{};
    clock_contract.producer_domain =
        kinetic::performance::ClockDomainId::Monotonic;
    clock_contract.consumer_domain =
        kinetic::performance::ClockDomainId::Monotonic;
    clock_contract.minimum_samples = 16U;
    clock_contract.max_jitter_ns = 1'000'000U;
    kinetic::performance::ClockTraceWireBuffer<32U> wire;
    const auto encoded = kinetic::performance::encodeClockCalibrationTrace(
        calibration_trace, wire);
    if (!encoded.valid()) {
        std::cerr << "clock_trace_encode=fail\n";
        return 1;
    }
    const auto replayed = kinetic::performance::replayClockCalibrationWire<32U>(
        std::span<const std::byte>(wire.bytes.data(), wire.size),
        clock_contract, nowNs(), 0U);
    if (!replayed.valid()) {
        std::cerr << "clock_calibration=fail\n";
        return 1;
    }
    kinetic::performance::ClockProfilePublisher profile_publisher;
    kinetic::performance::ClockProfileLeasePolicy lease_policy{};
    lease_policy.refresh_lead_ns = 5'000'000'000U;
    lease_policy.max_profile_age_ns = 60'000'000'000U;
    const kinetic::performance::ClockProfileRefreshSchedule refresh_schedule{
        512U, 1'000'000'000U};

    kinetic::performance::LatencyCampaignConfig config{};
    config.warmup_samples = kWarmup;
    config.sample_capacity = kSamples;
    config.budget = kinetic::performance::LatencyBudget{
        kSamples, 100'000U, 500'000U, 1'000'000U};

    for (std::size_t run = 0U; run < kRuns; ++run) {
        const std::uint64_t calibrated_at_ns = nowNs();
        const auto refreshed_profile =
            kinetic::performance::makeClockCalibrationProfile(
                clock_contract, replayed.deployment.report.calibration,
                calibrated_at_ns, 0U);
        if (!refreshed_profile.valid() ||
            !profile_publisher
                 .tryPublish(refreshed_profile.profile, calibrated_at_ns)
                 .valid()) {
            std::cerr << "clock_profile_publication=fail run=" << run << '\n';
            return 1;
        }
        kinetic::performance::LeasedEndToEndLatencyCampaign<4096U> campaign(
            50U, config, clock_contract, lease_policy);
        kinetic::performance::ClockProfileRefreshScheduler refresh_scheduler(
            lease_policy, refresh_schedule);
        const std::uint64_t lease_now_ns = nowNs();
        const auto lease = campaign.refresh(profile_publisher, lease_now_ns);
        if (!lease.usable() || lease.publication.generation != run + 1U) {
            std::cerr << "clock_profile_lease=fail run=" << run << '\n';
            return 1;
        }
        refresh_scheduler.acceptLease(lease, lease_now_ns);
        ++lease_refreshes;
        const std::uint64_t total_samples = kWarmup + kSamples;
        for (std::uint64_t sample = 0U; sample < total_samples; ++sample) {
            auto record = makeRecord(++sequence);
            while (!data.tryPush(record)) {
            }
            const auto poll = pump.poll(1U);
            sink += poll.applied_records;
            const std::uint64_t consumer_ts_ns = nowNs();
            if (!campaign.observe(record, consumer_ts_ns).accepted()) {
                std::cerr << "leased_observation=fail run=" << run << '\n';
                return 1;
            }
            refresh_scheduler.onEvent();
            if (refresh_scheduler.shouldRefresh(consumer_ts_ns)) {
                const auto refreshed =
                    campaign.refresh(profile_publisher, consumer_ts_ns);
                if (!refreshed.usable()) {
                    std::cerr << "scheduled_profile_refresh=fail run=" << run
                              << '\n';
                    return 1;
                }
                refresh_scheduler.acceptLease(refreshed, consumer_ts_ns);
                ++lease_refreshes;
            }
        }
        results[run] = campaign.result();
    }

    std::uint64_t worst_p50 = 0U;
    std::uint64_t worst_p99 = 0U;
    std::uint64_t worst_p999 = 0U;
    std::uint64_t invalid = 0U;
    std::uint64_t regressions = 0U;
    std::uint64_t lease_rejections = 0U;
    std::size_t accepted_runs = 0U;
    for (const auto& result : results) {
        if (result.accepted) {
            ++accepted_runs;
        }
        invalid += result.latency.invalid_timestamps;
        regressions += result.latency.clock_regressions;
        lease_rejections += result.lease_rejections;
        if (result.latency.campaign.gate.p50_ns > worst_p50) {
            worst_p50 = result.latency.campaign.gate.p50_ns;
        }
        if (result.latency.campaign.gate.p99_ns > worst_p99) {
            worst_p99 = result.latency.campaign.gate.p99_ns;
        }
        if (result.latency.campaign.gate.p999_ns > worst_p999) {
            worst_p999 = result.latency.campaign.gate.p999_ns;
        }
    }
    const bool accepted = accepted_runs == kRuns && invalid == 0U &&
                          regressions == 0U && lease_rejections == 0U &&
                          profile_publisher.generation() == kRuns;
    std::cout << "runs=" << kRuns << " accepted_runs=" << accepted_runs
              << " worst_p50_ns=" << worst_p50
              << " worst_p99_ns=" << worst_p99
              << " worst_p999_ns=" << worst_p999 << " invalid=" << invalid
              << " regressions=" << regressions
              << " lease_rejections=" << lease_rejections
              << " lease_refreshes=" << lease_refreshes
              << " profile_generation=" << profile_publisher.generation()
              << " gate=" << (accepted ? "pass" : "fail") << " sink=" << sink
              << '\n';
    return accepted && sink == kRuns * (kWarmup + kSamples) ? 0 : 1;
}
