#pragma once

#include "kinetic/performance/ClockProfileLease.h"

#include <cstdint>
#include <limits>

namespace kinetic::performance {

struct ClockProfileRefreshSchedule final {
    std::uint64_t max_events_between_refresh{4096U};
    std::uint64_t max_time_between_refresh_ns{1'000'000'000U};
};

struct ClockProfileRefreshState final {
    bool profile_active{false};
    bool refresh_required{true};
    std::uint64_t profile_generation{};
    std::uint64_t events_since_refresh{};
    std::uint64_t refresh_deadline_ns{};
    ClockProfileLeaseStatus lease_status{ClockProfileLeaseStatus::Missing};
};

[[nodiscard]] inline std::uint64_t saturatingAdd(
    const std::uint64_t left, const std::uint64_t right) noexcept {
    return left > std::numeric_limits<std::uint64_t>::max() - right
               ? std::numeric_limits<std::uint64_t>::max()
               : left + right;
}

[[nodiscard]] inline std::uint64_t guardedDeadline(
    const std::uint64_t boundary_ns,
    const std::uint64_t guard_ns) noexcept {
    return boundary_ns > guard_ns ? boundary_ns - guard_ns : 0U;
}

class ClockProfileRefreshScheduler final {
public:
    ClockProfileRefreshScheduler(
        const ClockProfileLeasePolicy& lease_policy,
        const ClockProfileRefreshSchedule& schedule) noexcept
        : lease_policy_(lease_policy), schedule_(schedule) {}

    void acceptLease(const ClockProfileLeaseResult& lease,
                     const std::uint64_t now_ns) noexcept {
        state_.lease_status = lease.status;
        state_.events_since_refresh = 0U;
        if (!lease.usable()) {
            state_.profile_active = false;
            state_.refresh_required = true;
            state_.refresh_deadline_ns = now_ns;
            return;
        }

        state_.profile_active = true;
        state_.profile_generation = lease.publication.generation;
        state_.refresh_required =
            lease.status == ClockProfileLeaseStatus::RefreshDue;
        std::uint64_t deadline =
            schedule_.max_time_between_refresh_ns == 0U
                ? std::numeric_limits<std::uint64_t>::max()
                : saturatingAdd(now_ns,
                                schedule_.max_time_between_refresh_ns);
        if (lease.profile.expires_at_ns != 0U) {
            const std::uint64_t expiry_deadline = guardedDeadline(
                lease.profile.expires_at_ns, lease_policy_.refresh_lead_ns);
            if (expiry_deadline < deadline) {
                deadline = expiry_deadline;
            }
        }
        if (lease_policy_.max_profile_age_ns != 0U) {
            const std::uint64_t maximum_age_boundary = saturatingAdd(
                lease.profile.calibrated_at_ns,
                lease_policy_.max_profile_age_ns);
            const std::uint64_t age_deadline = guardedDeadline(
                maximum_age_boundary, lease_policy_.refresh_lead_ns);
            if (age_deadline < deadline) {
                deadline = age_deadline;
            }
        }
        state_.refresh_deadline_ns = deadline;
        if (deadline <= now_ns) {
            state_.refresh_required = true;
        }
    }

    void onEvent() noexcept {
        if (state_.events_since_refresh !=
            std::numeric_limits<std::uint64_t>::max()) {
            ++state_.events_since_refresh;
        }
        if (schedule_.max_events_between_refresh != 0U &&
            state_.events_since_refresh >=
                schedule_.max_events_between_refresh) {
            state_.refresh_required = true;
        }
    }

    [[nodiscard]] bool shouldRefresh(const std::uint64_t now_ns) noexcept {
        if (!state_.profile_active ||
            now_ns >= state_.refresh_deadline_ns) {
            state_.refresh_required = true;
        }
        return state_.refresh_required;
    }

    [[nodiscard]] const ClockProfileRefreshState& state() const noexcept {
        return state_;
    }

private:
    ClockProfileLeasePolicy lease_policy_{};
    ClockProfileRefreshSchedule schedule_{};
    ClockProfileRefreshState state_{};
};

}  // namespace kinetic::performance
