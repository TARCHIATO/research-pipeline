#include "research/risk_liquidation.hpp"
#include <algorithm>
namespace research::risk_liquidation {
namespace {
__extension__ typedef unsigned __int128 Wide;
Result<Duration> duration(Wide numerator, std::uint64_t denominator) noexcept {
    if (!denominator)
        return {{}, Status::infeasible};
    const auto value = numerator / denominator + (numerator % denominator != 0);
    if (value > UINT64_MAX)
        return {{}, Status::overflow};
    return {{static_cast<std::uint64_t>(value)}, Status::ok};
}
} // namespace
bool valid(Config c, Duration h) noexcept {
    return c.enabled ? c.burst.value > 0 && c.burst.value <= max_policy_quantity && h.value > 0
                     : c.burst.value == 0;
}
Status Pacer::advance(Time now) noexcept {
    if (!config_.enabled)
        return Status::unsupported;
    if (!valid(config_, horizon_))
        return Status::invalid;
    if (now.value < clock_.value)
        return Status::future;
    if (active_) {
        if (now.value > until_.value) {
            active_ = false;
            credit_ = 0;
            status_ = Status::stale;
        } else {
            const auto maximum =
                static_cast<Wide>(std::min(config_.burst.value, rate_.value)) * horizon_.value;
            credit_ = std::min(maximum, credit_ + static_cast<Wide>(rate_.value) *
                                                      (now.value - clock_.value));
        }
    }
    clock_ = now;
    return Status::ok;
}
Status Pacer::publish(Quantity capacity, Time until, Time now) noexcept {
    if (capacity.value < 0 || capacity.value > max_policy_quantity || until.value < now.value)
        return Status::invalid;
    const auto s = advance(now);
    if (s != Status::ok)
        return s;
    const auto maximum =
        static_cast<Wide>(std::min(config_.burst.value, capacity.value)) * horizon_.value;
    credit_ = initialized_ ? std::min(credit_, maximum) : maximum;
    initialized_ = active_ = true;
    rate_ = capacity;
    until_ = until;
    status_ = Status::ok;
    return Status::ok;
}
Status Pacer::withdraw(Time now) noexcept {
    const auto s = advance(now);
    if (s != Status::ok)
        return s;
    active_ = false;
    credit_ = 0;
    rate_ = {};
    status_ = Status::unavailable;
    return Status::ok;
}
Status Pacer::reserve(Quantity q, Time now) noexcept {
    if (q.value <= 0 || q.value > max_policy_quantity)
        return Status::invalid;
    const auto s = advance(now);
    if (s != Status::ok)
        return s;
    if (!active_)
        return status_;
    const auto debit = static_cast<Wide>(q.value) * horizon_.value;
    if (debit > credit_)
        return Status::infeasible;
    credit_ -= debit;
    return Status::ok;
}
PaceView Pacer::view(Time now) const noexcept {
    auto p = *this;
    const auto s = p.advance(now);
    PaceView v{};
    v.status = s == Status::ok ? p.status_ : s;
    v.initialized = p.initialized_;
    v.active = p.active_;
    v.clock = p.clock_;
    v.valid_until = p.until_;
    v.horizon = p.horizon_;
    v.rate = p.rate_;
    v.burst = p.config_.burst;
    v.credit_lo = static_cast<std::uint64_t>(p.credit_);
    v.credit_hi = static_cast<std::uint64_t>(p.credit_ >> 64);
    if (v.status != Status::ok)
        return v;
    v.available = {static_cast<std::int64_t>(p.credit_ / p.horizon_.value)};
    if (v.available.value > 0) {
        v.next_status = Status::ok;
        v.next_unit = now;
    } else if (p.rate_.value > 0) {
        const auto wait = duration(static_cast<Wide>(p.horizon_.value) - p.credit_,
                                   static_cast<std::uint64_t>(p.rate_.value));
        if (!wait || wait.value.value > UINT64_MAX - now.value)
            v.next_status = Status::overflow;
        else if (wait.value.value > p.until_.value - now.value)
            v.next_status = Status::stale;
        else {
            v.next_status = Status::ok;
            v.next_unit = {now.value + wait.value.value};
        }
    } else
        v.next_status = Status::infeasible;
    return v;
}
Result<Duration> Pacer::ideal_delay(Quantity workload, Time now) const noexcept {
    if (workload.value < 0)
        return {{}, Status::invalid};
    if (!workload.value)
        return {{}, Status::ok};
    const auto v = view(now);
    if (v.status != Status::ok)
        return {{}, v.status};
    const auto required = static_cast<Wide>(workload.value) * horizon_.value;
    const auto credit = (static_cast<Wide>(v.credit_hi) << 64) | v.credit_lo;
    if (required <= credit)
        return {{}, Status::ok};
    return duration(required - credit, static_cast<std::uint64_t>(v.rate.value));
}
Forecast forecast(Quantity workload, Quantity capacity, Quantity used, Duration h, Money stress,
                  bool live, const Pacer* pacer, Time now) noexcept {
    Forecast f{};
    f.workload = workload;
    f.capacity = capacity;
    f.horizon = h;
    f.stress_loss = stress;
    f.live_commitments = live;
    if (workload.value < 0 || capacity.value < 0 || capacity.value > max_policy_quantity ||
        used.value < 0 || stress.value < 0 || !h.value) {
        f.status = Status::invalid;
        return f;
    }
    f.quota_remaining = {std::max<std::int64_t>(0, capacity.value - used.value)};
    f.quota_release_required = workload.value > f.quota_remaining.value;
    const auto steady = workload.value == 0 ? Result<Duration>{{}, Status::ok}
                                            : duration(static_cast<Wide>(workload.value) * h.value,
                                                       static_cast<std::uint64_t>(capacity.value));
    f.status = steady.status;
    if (!steady) {
        f.reason = steady.status == Status::infeasible ? Reason::no_capacity : Reason::numeric;
        return f;
    }
    f.steady_defined = true;
    f.steady_duration = steady.value;
    f.steady_within_horizon = steady.value.value <= h.value;
    if (pacer) {
        const auto paced = pacer->ideal_delay(workload, now);
        f.pacing_status = paced.status;
        if (paced) {
            f.pacing_defined = true;
            f.pacing_delay = paced.value;
            const auto v = pacer->view(now);
            f.beyond_validity =
                workload.value > 0 && (v.status != Status::ok || now.value > v.valid_until.value ||
                                       paced.value.value > v.valid_until.value - now.value);
        }
    }
    f.reason = live                       ? Reason::live_commitments
               : f.quota_release_required ? Reason::quota_release
               : f.beyond_validity        ? Reason::beyond_validity
               : !f.steady_within_horizon ? Reason::exceeds_horizon
                                          : Reason::ready;
    return f;
}
} // namespace research::risk_liquidation
