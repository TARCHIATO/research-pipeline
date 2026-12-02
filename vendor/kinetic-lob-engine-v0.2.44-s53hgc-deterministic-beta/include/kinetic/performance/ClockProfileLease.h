#pragma once

#include "kinetic/performance/ClockProfilePublisher.h"

#include <cstdint>

namespace kinetic::performance {

struct ClockProfileLeasePolicy final {
    std::uint64_t refresh_lead_ns{};
    std::uint64_t max_profile_age_ns{};
};

enum class ClockProfileLeaseStatus : std::uint8_t {
    Usable = 0,
    RefreshDue = 1,
    Missing = 2,
    Contended = 3,
    Expired = 4,
    Stale = 5,
    ClockRegression = 6,
    InvalidProfile = 7,
};

struct ClockProfileLeaseResult final {
    ClockProfileLeaseStatus status{ClockProfileLeaseStatus::Missing};
    ClockProfileReadResult publication{};
    ClockCalibrationProfile profile{};
    std::uint64_t age_ns{};
    std::uint64_t remaining_ns{};

    [[nodiscard]] bool usable() const noexcept {
        return status == ClockProfileLeaseStatus::Usable ||
               status == ClockProfileLeaseStatus::RefreshDue;
    }

    [[nodiscard]] bool refreshRequired() const noexcept {
        return status == ClockProfileLeaseStatus::RefreshDue ||
               status == ClockProfileLeaseStatus::Missing ||
               status == ClockProfileLeaseStatus::Expired ||
               status == ClockProfileLeaseStatus::Stale;
    }
};

[[nodiscard]] inline ClockProfileLeaseResult evaluateClockProfileLease(
    const ClockProfilePublisher& publisher,
    const ClockProfileLeasePolicy& policy,
    const std::uint64_t now_ns) noexcept {
    ClockProfileLeaseResult result{};
    result.publication = publisher.tryRead(now_ns, result.profile);
    if (result.publication.status == ClockProfileReadStatus::Empty) {
        result.status = ClockProfileLeaseStatus::Missing;
        return result;
    }
    if (result.publication.status == ClockProfileReadStatus::Contended) {
        result.status = ClockProfileLeaseStatus::Contended;
        return result;
    }
    if (result.publication.status == ClockProfileReadStatus::InvalidProfile) {
        result.status =
            result.publication.profile_status == ClockProfileStatus::Expired
                ? ClockProfileLeaseStatus::Expired
                : ClockProfileLeaseStatus::InvalidProfile;
        return result;
    }
    if (result.profile.calibrated_at_ns > now_ns) {
        result.status = ClockProfileLeaseStatus::ClockRegression;
        return result;
    }

    result.age_ns = now_ns - result.profile.calibrated_at_ns;
    if (policy.max_profile_age_ns != 0U &&
        result.age_ns > policy.max_profile_age_ns) {
        result.status = ClockProfileLeaseStatus::Stale;
        return result;
    }
    if (result.profile.expires_at_ns == 0U) {
        result.status = ClockProfileLeaseStatus::Usable;
        return result;
    }
    result.remaining_ns = result.profile.expires_at_ns - now_ns;
    result.status = result.remaining_ns <= policy.refresh_lead_ns
                        ? ClockProfileLeaseStatus::RefreshDue
                        : ClockProfileLeaseStatus::Usable;
    return result;
}

[[nodiscard]] inline ClockProfileLeaseResult evaluateClockProfileLease(
    const ClockProfilePublisher& publisher,
    const ClockProfileLeasePolicy& policy,
    const ClockCalibrationContract& contract,
    const std::uint64_t now_ns) noexcept {
    ClockProfileLeaseResult result =
        evaluateClockProfileLease(publisher, policy, now_ns);
    if (!result.usable()) {
        return result;
    }
    const ClockProfileLoadResult loaded =
        loadClockCalibrationProfile(result.profile, contract, now_ns);
    if (!loaded.valid()) {
        result.status = ClockProfileLeaseStatus::InvalidProfile;
        result.publication.profile_status = loaded.status;
    }
    return result;
}

}  // namespace kinetic::performance
