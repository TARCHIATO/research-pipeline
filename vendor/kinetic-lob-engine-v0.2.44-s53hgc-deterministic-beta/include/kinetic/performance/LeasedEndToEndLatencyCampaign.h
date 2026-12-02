#pragma once

#include "kinetic/performance/ClockProfileLease.h"
#include "kinetic/performance/EndToEndLatencyCampaign.h"

#include <cstddef>
#include <cstdint>

namespace kinetic::performance {

enum class LeasedObservationStatus : std::uint8_t {
    Accepted = 0,
    NoUsableProfile = 1,
    ProfileExpired = 2,
    ClockRegression = 3,
};

struct LeasedObservationResult final {
    LeasedObservationStatus status{LeasedObservationStatus::NoUsableProfile};
    std::uint64_t profile_generation{};

    [[nodiscard]] bool accepted() const noexcept {
        return status == LeasedObservationStatus::Accepted;
    }
};

struct LeasedEndToEndLatencyResult final {
    bool accepted{false};
    bool profile_active{false};
    bool refresh_due{false};
    std::uint64_t profile_generation{};
    std::uint64_t lease_rejections{};
    std::uint64_t profile_expirations{};
    std::uint64_t clock_regressions{};
    ClockProfileLeaseStatus lease_status{ClockProfileLeaseStatus::Missing};
    EndToEndLatencyResult latency{};
};

template <std::size_t BucketCount>
class LeasedEndToEndLatencyCampaign final {
public:
    LeasedEndToEndLatencyCampaign(
        const std::uint64_t bucket_width_ns,
        const LatencyCampaignConfig config,
        const ClockCalibrationContract& contract,
        const ClockProfileLeasePolicy& lease_policy) noexcept
        : campaign_(bucket_width_ns, config),
          contract_(contract),
          lease_policy_(lease_policy) {}

    [[nodiscard]] ClockProfileLeaseResult refresh(
        const ClockProfilePublisher& publisher,
        const std::uint64_t now_ns) noexcept {
        const ClockProfileLeaseResult lease = evaluateClockProfileLease(
            publisher, lease_policy_, contract_, now_ns);
        lease_status_ = lease.status;
        if (!lease.usable()) {
            profile_active_ = false;
            refresh_due_ = lease.refreshRequired();
            return lease;
        }
        profile_ = lease.profile;
        profile_generation_ = lease.publication.generation;
        profile_active_ = true;
        refresh_due_ = lease.status == ClockProfileLeaseStatus::RefreshDue;
        return lease;
    }

    [[nodiscard]] LeasedObservationResult observe(
        const contract::CanonicalRecord& record,
        const std::uint64_t consumer_ts_ns) noexcept {
        if (!profile_active_) {
            ++lease_rejections_;
            return {LeasedObservationStatus::NoUsableProfile,
                    profile_generation_};
        }
        if (consumer_ts_ns < profile_.calibrated_at_ns) {
            profile_active_ = false;
            lease_status_ = ClockProfileLeaseStatus::ClockRegression;
            ++lease_rejections_;
            ++clock_regressions_;
            return {LeasedObservationStatus::ClockRegression,
                    profile_generation_};
        }
        if (profile_.expires_at_ns != 0U &&
            consumer_ts_ns > profile_.expires_at_ns) {
            profile_active_ = false;
            refresh_due_ = true;
            lease_status_ = ClockProfileLeaseStatus::Expired;
            ++lease_rejections_;
            ++profile_expirations_;
            return {LeasedObservationStatus::ProfileExpired,
                    profile_generation_};
        }
        campaign_.observe(record, consumer_ts_ns, profile_.offset_ns);
        return {LeasedObservationStatus::Accepted, profile_generation_};
    }

    [[nodiscard]] LeasedEndToEndLatencyResult result() const noexcept {
        LeasedEndToEndLatencyResult result{};
        result.profile_active = profile_active_;
        result.refresh_due = refresh_due_;
        result.profile_generation = profile_generation_;
        result.lease_rejections = lease_rejections_;
        result.profile_expirations = profile_expirations_;
        result.clock_regressions = clock_regressions_;
        result.lease_status = lease_status_;
        result.latency = campaign_.result();
        result.accepted = result.latency.accepted &&
                          result.lease_rejections == 0U;
        return result;
    }

private:
    EndToEndLatencyCampaign<BucketCount> campaign_;
    ClockCalibrationContract contract_{};
    ClockProfileLeasePolicy lease_policy_{};
    ClockCalibrationProfile profile_{};
    ClockProfileLeaseStatus lease_status_{ClockProfileLeaseStatus::Missing};
    std::uint64_t profile_generation_{};
    std::uint64_t lease_rejections_{};
    std::uint64_t profile_expirations_{};
    std::uint64_t clock_regressions_{};
    bool profile_active_{false};
    bool refresh_due_{false};
};

}  // namespace kinetic::performance
