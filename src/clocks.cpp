#include "research/clocks.hpp"
#include <algorithm>
#include <limits>
namespace research {
ClockAssessment assess_clocks(const ClockReading& r, const ClockCalibration& c,
                              const ClockPolicy& p) noexcept {
    ClockAssessment out{};
    if (r.source_domain == 0 || r.local_domain == 0 || p.maximum_availability_age.value == 0 ||
        r.source_domain != c.source_domain || r.local_domain != c.local_domain) {
        out.status = Status::incompatible;
        return out;
    }
    if (r.checked.value < r.received.value) {
        out.status = Status::future;
        return out;
    }
    out.availability_age = {r.checked.value - r.received.value};
    if (out.availability_age.value > p.maximum_availability_age.value) {
        out.status = Status::stale;
        return out;
    }
    if (!c.synchronized) {
        out.status = p.require_source_delay ? Status::unavailable : Status::ok;
        return out;
    }
    if (c.revision == 0 || c.valid_until.value < c.valid_from.value ||
        c.uncertainty.value > p.maximum_uncertainty.value) {
        out.status = Status::invalid;
        return out;
    }
    if (r.received.value < c.valid_from.value || r.checked.value > c.valid_until.value) {
        out.status = Status::stale;
        return out;
    }
    __extension__ typedef __int128 Wide;
    const auto center = static_cast<Wide>(r.source.value) + c.offset_ns;
    const auto lower = center - c.uncertainty.value, upper = center + c.uncertainty.value;
    if (lower < 0 || upper > std::numeric_limits<std::uint64_t>::max()) {
        out.status = Status::overflow;
        return out;
    }
    if (lower > static_cast<Wide>(r.received.value)) {
        out.status = Status::future;
        return out;
    }
    out.source_delay_known = true;
    out.source_delay_lower = {
        upper >= static_cast<Wide>(r.received.value)
            ? 0
            : static_cast<std::uint64_t>(static_cast<Wide>(r.received.value) - upper)};
    out.source_delay_upper = {
        static_cast<std::uint64_t>(static_cast<Wide>(r.received.value) - lower)};
    out.status =
        out.source_delay_upper.value > p.maximum_source_delay.value ? Status::stale : Status::ok;
    return out;
}
Result<Time> MonotonicTimeline::sample(Time raw) noexcept {
    if (status_ != Status::ok)
        return {{}, status_};
    if (raw.value < raw_last_.value) {
        status_ = Status::invalid;
        return {{}, status_};
    }
    raw_last_ = raw;
    const auto elapsed = raw.value - raw_origin_.value;
    if (elapsed > UINT64_MAX - logical_origin_.value) {
        status_ = Status::overflow;
        return {{}, status_};
    }
    return {{logical_origin_.value + elapsed}, Status::ok};
}
} // namespace research
