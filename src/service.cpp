#include "research/service.hpp"
namespace research {
bool valid_service_policy(const ServicePolicy& p) noexcept {
    return (!p.require_outbox || p.required) &&
           (!p.required ||
            (p.authority != 0 && p.heartbeat.value > 0 &&
             p.clocks.maximum_availability_age.value > 0 && p.clocks.require_source_delay));
}
void ServiceState::fault(Status reason, Time now) noexcept {
    view_.phase = ServicePhase::suspended;
    view_.reason = reason == Status::ok ? Status::invalid : reason;
    view_.fence = now;
    view_.snapshot = false;
    view_.snapshot_time = {};
}
Status ServiceState::command(const ServiceCommand& c, Time now) noexcept {
    if (!policy_.required || c.authority != policy_.authority || c.id == 0 ||
        view_.command == UINT64_MAX || c.id != view_.command + 1) {
        fault(Status::incompatible, now);
        return Status::incompatible;
    }
    if (c.kind == ServiceKind::boot) {
        if (c.boot == 0 || c.boot <= view_.boot || c.expected_boot != view_.boot) {
            fault(Status::incompatible, now);
            return Status::incompatible;
        }
        view_ = {c.boot, c.id, ServicePhase::preparing, Status::unavailable, {}, now, {}, false};
        return Status::ok;
    }
    if (c.boot == 0 || c.boot != view_.boot) {
        fault(Status::incompatible, now);
        return Status::incompatible;
    }
    if (c.kind == ServiceKind::calibration) {
        const auto& a = c.calibration;
        if (!a.synchronized || a.source_domain == 0 || a.local_domain != view_.boot ||
            a.revision == 0 || a.revision <= view_.calibration.revision ||
            a.valid_from.value > now.value || a.valid_until.value < now.value ||
            a.uncertainty.value > policy_.clocks.maximum_uncertainty.value) {
            fault(Status::invalid, now);
            return Status::invalid;
        }
        view_.calibration = a;
        view_.command = c.id;
        view_.phase = ServicePhase::preparing;
        view_.snapshot = false;
        view_.snapshot_time = {};
        view_.fence = now;
        view_.reason = Status::unavailable;
        return Status::ok;
    }
    if (c.kind == ServiceKind::fault) {
        if (c.reason == Status::ok) {
            fault(Status::invalid, now);
            return Status::invalid;
        }
        view_.command = c.id;
        fault(c.reason, now);
        return Status::ok;
    }
    if (c.kind == ServiceKind::resume) {
        if (!view_.snapshot || view_.snapshot_time.value <= view_.fence.value ||
            view_.calibration.revision == 0 || now.value > view_.calibration.valid_until.value ||
            view_.phase != ServicePhase::preparing) {
            fault(Status::unavailable, now);
            return Status::unavailable;
        }
        view_.command = c.id;
        view_.phase = ServicePhase::admitted;
        view_.reason = Status::ok;
        return Status::ok;
    }
    fault(Status::invalid, now);
    return Status::invalid;
}
Status ServiceState::clock_header(const ClockEnvelope& e, Time now) const noexcept {
    const auto& c = view_.calibration;
    if (view_.boot == 0 || e.boot != view_.boot || e.source_domain != c.source_domain ||
        e.revision == 0 || e.revision != c.revision || c.local_domain != view_.boot)
        return Status::incompatible;
    if (e.received.value > now.value)
        return Status::future;
    if (e.received.value < c.valid_from.value || now.value > c.valid_until.value ||
        now.value - e.received.value > policy_.clocks.maximum_availability_age.value)
        return Status::stale;
    return Status::ok;
}
Result<Time> ServiceState::normalize(Time raw, const ClockEnvelope& e, Time now) const noexcept {
    const auto h = clock_header(e, now);
    if (h != Status::ok)
        return {{}, h};
    const auto& c = view_.calibration;
    const auto assessment =
        assess_clocks({e.source_domain, view_.boot, raw, e.received, now}, c, policy_.clocks);
    if (assessment.status != Status::ok)
        return {{}, assessment.status};
    // Lower bound: native age is conservatively availability_age + maximum delay.
    __extension__ typedef __int128 Wide;
    const auto mapped = static_cast<Wide>(raw.value) + c.offset_ns - c.uncertainty.value;
    if (mapped < 0 || mapped > UINT64_MAX)
        return {{}, Status::overflow};
    return {{static_cast<std::uint64_t>(mapped)}, Status::ok};
}
Status ServiceState::snapshot(Time observed, Time now) noexcept {
    if (observed.value <= view_.fence.value || observed.value > now.value) {
        fault(Status::stale, now);
        return Status::stale;
    }
    view_.snapshot = true;
    view_.snapshot_time = observed;
    view_.phase = ServicePhase::preparing;
    view_.reason = Status::unavailable;
    return Status::ok;
}
bool ServiceState::expire(Time now) noexcept {
    if (view_.calibration.revision != 0 && now.value > view_.calibration.valid_until.value &&
        view_.phase != ServicePhase::suspended) {
        fault(Status::stale, now);
        return true;
    }
    return false;
}
Result<Time> ServiceState::next_wakeup(Time now) const noexcept {
    const auto until = view_.calibration.valid_until.value;
    if (view_.calibration.revision != 0 && until != UINT64_MAX && until >= now.value &&
        view_.phase != ServicePhase::suspended)
        return {{until + 1}, Status::ok};
    return {{}, Status::unavailable};
}
} // namespace research
