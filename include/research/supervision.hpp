#pragma once
#include "research/contracts.hpp"
#include <initializer_list>
#include <limits>
namespace research {
enum class OperationalState : std::uint8_t { normal, degraded, reduce_only, suspended, recovering };
struct SupervisorConfig final {
    Duration degrade_after{500'000'000}, expire_after{1'000'000'000};
};
struct Permission final {
    OperationalState state{OperationalState::suspended};
    Status reason{Status::unavailable};
    bool may_increase{}, may_reduce{};
};
class Supervisor final {
    SupervisorConfig config_{};
    Stamp latest_{};
    Observation latest_observation_{};
    Identity authorized_{};
    Status fault_{Status::unavailable};
    Time last_now_{};
    bool initialized_{}, needs_snapshot_{true};

  public:
    explicit Supervisor(SupervisorConfig config) noexcept : config_(config) {}
    void invalidate(Status reason) noexcept {
        needs_snapshot_ = true;
        fault_ = reason;
    }
    // Administrative recovery event, distinct from an arbitrary incoming quote.
    void authorize_identity(Identity expected) noexcept {
        authorized_ = expected;
        needs_snapshot_ = true;
        fault_ = Status::incompatible;
    }
    [[nodiscard]] Status observe(const Observation& o, Time now) noexcept {
        if (config_.degrade_after.value > config_.expire_after.value ||
            config_.expire_after.value == 0)
            return fault_ = Status::invalid;
        if (now.value < last_now_.value) {
            needs_snapshot_ = true;
            return fault_ = Status::invalid;
        }
        last_now_ = now;
        if (o.stamp.available.value > now.value) {
            needs_snapshot_ = true;
            return fault_ = Status::future;
        }
        if (o.stamp.identity.session == 0 || o.stamp.identity.generation == 0 ||
            o.stamp.identity.instrument == 0 || o.stamp.sequence == 0 || o.bid.value <= 0 ||
            o.ask.value < o.bid.value || o.bid_size.value < 0 || o.ask_size.value < 0 ||
            o.stamp.quality != Quality::valid) {
            needs_snapshot_ = true;
            return fault_ = Status::invalid;
        }
        const bool same = initialized_ && latest_.identity == o.stamp.identity;
        if (initialized_ && !same && authorized_ != o.stamp.identity) {
            needs_snapshot_ = true;
            return fault_ = Status::incompatible;
        }
        if (same && o.stamp.sequence == latest_.sequence) {
            if (o == latest_observation_)
                return Status::duplicate;
            needs_snapshot_ = true;
            return fault_ = Status::conflict;
        }
        if (same && o.stamp.sequence < latest_.sequence) {
            needs_snapshot_ = true;
            return fault_ = Status::incompatible;
        }
        if (same && o.stamp.available.value < latest_.available.value) {
            needs_snapshot_ = true;
            return fault_ = Status::invalid;
        }
        if (!o.stamp.full_snapshot && (needs_snapshot_ || !same)) {
            needs_snapshot_ = true;
            return fault_ = Status::incompatible;
        }
        if (same && !o.stamp.full_snapshot &&
            (latest_.sequence == std::numeric_limits<std::uint64_t>::max() ||
             o.stamp.sequence != latest_.sequence + 1)) {
            needs_snapshot_ = true;
            return fault_ = Status::gap;
        }
        latest_ = o.stamp;
        latest_observation_ = o;
        authorized_ = {};
        initialized_ = true;
        needs_snapshot_ = false;
        fault_ = Status::ok;
        return Status::ok;
    }
    [[nodiscard]] Permission check(Time now) noexcept {
        if (now.value < last_now_.value) {
            needs_snapshot_ = true;
            fault_ = Status::invalid;
            return {OperationalState::suspended, fault_, false, false};
        }
        last_now_ = now;
        return inspect(now);
    }
    [[nodiscard]] Permission inspect(Time now) const noexcept {
        if (now.value < last_now_.value)
            return {OperationalState::suspended, Status::invalid, false, false};
        if (!initialized_ || needs_snapshot_)
            return {OperationalState::suspended, fault_, false, false};
        if (now.value < latest_.available.value)
            return {OperationalState::suspended, Status::future, false, false};
        const auto age = now.value - latest_.available.value;
        if (age > config_.expire_after.value)
            return {OperationalState::reduce_only, Status::stale, false, false};
        if (age > config_.degrade_after.value)
            return {OperationalState::degraded, Status::stale, false, true};
        return {OperationalState::normal, Status::ok, true, true};
    }
    [[nodiscard]] Result<Time> next_wakeup(Time now) const noexcept {
        if (!initialized_ || needs_snapshot_)
            return {{}, Status::unavailable};
        for (const auto ttl : {config_.degrade_after, config_.expire_after}) {
            if (latest_.available.value < UINT64_MAX - ttl.value) {
                const Time deadline{latest_.available.value + ttl.value + 1};
                if (deadline.value > now.value)
                    return {deadline, Status::ok};
            }
        }
        return {{}, Status::unavailable};
    }
    [[nodiscard]] const Stamp& latest() const noexcept {
        return latest_;
    }
};
[[nodiscard]] inline Status validate_forecast(const Forecast& f, const Observation& o,
                                              Time now) noexcept {
    if (f.basis.identity != o.stamp.identity || f.basis.sequence != o.stamp.sequence ||
        f.basis.available != o.stamp.available)
        return Status::incompatible;
    if (f.basis.quality != Quality::valid || o.stamp.quality != Quality::valid ||
        f.model_version == 0 || f.horizon.value == 0 || f.available.value < f.basis.available.value)
        return Status::invalid;
    if (f.available.value > now.value || o.stamp.available.value > now.value)
        return Status::future;
    if (f.valid_until.value < f.available.value || now.value > f.valid_until.value)
        return Status::stale;
    return Status::ok;
}
} // namespace research
