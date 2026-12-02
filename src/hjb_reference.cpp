#include "research/hjb_reference.hpp"
#include <algorithm>
#include <cfenv>
#include <cmath>
#include <limits>
namespace research::hjb_reference {
namespace {
constexpr std::uint64_t maximum_duration = 10'000'000'000'000ULL;
bool nonzero(const ModelDigest& d) noexcept {
    return std::any_of(d.begin(), d.end(), [](auto x) { return x != 0; });
}
bool identity(Identity i) noexcept {
    return i.session && i.generation && i.instrument;
}
bool add(std::uint64_t a, std::uint64_t b, std::uint64_t& out) noexcept {
    if (b > UINT64_MAX - a)
        return false;
    out = a + b;
    return true;
}
std::uint64_t age_end(std::uint64_t a, std::uint64_t b) noexcept {
    std::uint64_t out{};
    return add(a, b, out) ? out : UINT64_MAX;
}
} // namespace
Conversion convert(const Request& r) noexcept {
    Conversion out{};
    const auto& m = r.mapping;
    const auto& c = r.context;
    const auto& f = r.forecast;
    out.shape = m.shape;
    const auto fail = [&](Status status, Cause cause, bool fallback = false) {
        out.status = status;
        out.cause = cause;
        out.fallback_eligible = fallback;
        return out;
    };
    if (std::fegetround() != FE_TONEAREST || !identity(m.identity) || !m.source ||
        !m.model_version || !m.version || !m.minimum_support || !nonzero(m.model_sha256) ||
        !nonzero(m.definition_sha256) || !m.horizon.value || m.horizon.value > maximum_duration ||
        m.latency.value > maximum_duration || !m.maximum_basis_age.value ||
        m.maximum_basis_age.value > maximum_duration || !m.maximum_publication_age.value ||
        m.maximum_publication_age.value > maximum_duration ||
        m.valid_until.value < m.available.value)
        return fail(Status::invalid, Cause::mapping);
    if (m.shape != Shape::constant && m.shape != Shape::linear_to_zero)
        return fail(Status::unsupported, Cause::mapping);
    if (!identity(c.basis.identity) || c.basis.identity != m.identity ||
        c.basis.quality != Quality::valid || !c.basis.sequence || !c.observation_event ||
        c.mapping_version != m.version)
        return fail(Status::incompatible, Cause::frame);
    if (c.basis.available.value > c.now.value || m.available.value > c.now.value ||
        m.model_available.value > c.now.value)
        return fail(Status::future, Cause::clock);
    if (c.now.value > m.valid_until.value ||
        c.now.value - c.basis.available.value > m.maximum_basis_age.value)
        return fail(Status::stale, Cause::frame);
    if (r.plan.start.value < c.now.value || r.plan.end.value <= r.plan.start.value ||
        r.plan.end.value - r.plan.start.value > maximum_duration)
        return fail(Status::invalid, Cause::plan);
    out.duration_seconds = static_cast<double>(r.plan.end.value - r.plan.start.value) / 1e9;
    if (!r.present) {
        if (c.latest_publication_event || r.publication_event)
            return fail(Status::incompatible, Cause::publication);
        return fail(Status::unavailable, Cause::missing, true);
    }
    if (!r.publication_event || r.publication_event != c.latest_publication_event)
        return fail(Status::incompatible, Cause::publication);
    if (f.source != m.source || f.model_version != m.model_version ||
        f.model_sha256 != m.model_sha256 || f.basis != c.basis ||
        f.based_on_event != c.observation_event || f.latency != m.latency || f.horizon != m.horizon)
        return fail(Status::incompatible, Cause::provenance);
    if (f.available.value < c.basis.available.value || f.available.value < m.available.value ||
        f.available.value < m.model_available.value || f.available.value > c.now.value ||
        f.valid_until.value < f.available.value)
        return fail(Status::future, Cause::clock);
    out.decision_until = {std::min({f.valid_until.value, m.valid_until.value,
                                    age_end(c.basis.available.value, m.maximum_basis_age.value),
                                    age_end(f.available.value, m.maximum_publication_age.value)})};

    if (static_cast<unsigned>(f.reason) > static_cast<unsigned>(Status::unsupported))
        return fail(Status::invalid, Cause::numeric);
    if (!std::isfinite(f.mean) || !std::isfinite(f.residual_second_moment) ||
        f.residual_second_moment < 0 || !std::isfinite(f.q10) || !std::isfinite(f.q50) ||
        !std::isfinite(f.q90) || f.q10 > f.q50 || f.q50 > f.q90)
        return fail(Status::invalid, Cause::numeric);
    if (f.origin == ForecastOrigin::absent) {
        if (f.reason == Status::ok || f.mean != 0 || f.residual_second_moment != 0 || f.q10 != 0 ||
            f.q50 != 0 || f.q90 != 0 || f.support || f.pooled || f.valid_until != f.available)
            return fail(Status::invalid, Cause::numeric);
        return fail(f.reason, Cause::missing,
                    f.reason == Status::unavailable || f.reason == Status::stale);
    }
    if (f.origin == ForecastOrigin::zero_reference) {
        if (f.reason != Status::unavailable || f.mean != 0 || f.support || f.q10 != 0 ||
            f.q50 != 0 || f.q90 != 0 || f.pooled)
            return fail(Status::invalid, Cause::numeric);
        return fail(Status::unavailable, Cause::zero_reference, true);
    }
    if (f.origin != ForecastOrigin::learned)
        return fail(Status::invalid, Cause::provenance);
    if (f.reason != Status::ok)
        return fail(f.reason, Cause::support, f.reason == Status::unavailable);
    if (c.now.value > out.decision_until.value)
        return fail(Status::stale, Cause::expired, true);
    if (f.support < m.minimum_support)
        return fail(Status::unavailable, Cause::support, true);
    // A nominal horizon does not identify the duration of irregular sampled labels.
    if (m.label_max_wait.value != 0)
        return fail(Status::incompatible, Cause::irregular_labels);
    std::uint64_t entry{}, exit{};
    if (!add(f.available.value, m.latency.value, entry) || !add(entry, m.horizon.value, exit))
        return fail(Status::overflow, Cause::clock);
    out.entry = {entry};
    out.exit = {exit};
    out.original_mean = f.mean;
    out.horizon_seconds = static_cast<double>(m.horizon.value) / 1e9;
    if (c.now.value >= exit)
        return fail(Status::stale, Cause::expired, true);
    if (r.plan.start.value < entry || r.plan.end.value > exit)
        return fail(Status::incompatible, Cause::window);
    const double amplitude =
        (m.shape == Shape::constant ? f.mean : 2 * f.mean) / out.horizon_seconds;
    if (!std::isfinite(amplitude) || std::abs(amplitude) > 1e6 || (f.mean != 0 && amplitude == 0))
        return fail(Status::overflow, Cause::numeric);
    if (m.shape == Shape::constant)
        out.drift_begin = out.drift_end = amplitude;
    else {
        // Subtract integral nanoseconds before converting; absolute epochs may exceed2^53.
        out.drift_begin = amplitude * static_cast<double>(exit - r.plan.start.value) /
                          static_cast<double>(m.horizon.value);
        out.drift_end = amplitude * static_cast<double>(exit - r.plan.end.value) /
                        static_cast<double>(m.horizon.value);
    }
    out.slice_mean = (out.drift_begin + out.drift_end) * .5 * out.duration_seconds;
    if (!std::isfinite(out.slice_mean))
        return fail(Status::overflow, Cause::numeric);
    out.status = Status::ok;
    out.cause = Cause::ready;
    return out;
}
Build build(hjb_candidate::Grid& grid, const Request& r, Economics e, std::uint32_t n,
            bool fallback) noexcept {
    Build out{};
    out.conversion = convert(r);
    out.built_at = r.context.now;
    out.model_version = r.mapping.model_version;
    out.mapping_version = r.mapping.version;
    out.publication_event = r.publication_event;
    if (out.conversion.status != Status::ok && !(fallback && out.conversion.fallback_eligible)) {
        (void)hjb_candidate::build(grid, {});
        out.status = out.conversion.status;
        return out;
    }
    const bool informed = out.conversion.status == Status::ok;
    const std::array<hjb_oracle::Knot, 2> curve{
        {{0, e.eta, e.risk, informed ? out.conversion.drift_begin : 0},
         {out.conversion.duration_seconds, e.eta, e.risk,
          informed ? out.conversion.drift_end : 0}}};
    out.numerical = hjb_candidate::build(grid, {curve, e.terminal, n});
    out.status = out.numerical.status;
    if (out.status == Status::ok) {
        out.selection = informed ? Selection::informed : Selection::zero_drift;
        out.reference_until = informed ? out.conversion.decision_until
                                       : Time{std::min(r.mapping.valid_until.value,
                                                       age_end(r.context.basis.available.value,
                                                               r.mapping.maximum_basis_age.value))};
    }
    return out;
}
Build Reference::rebuild(const Request& r, Economics e, std::uint32_t n, bool fallback) noexcept {
    context_ = r.context;
    plan_ = r.plan;
    result_ = hjb_reference::build(grid_, r, e, n, fallback);
    return result_;
}
hjb_candidate::Evaluation Reference::evaluate(const Context& c, Time at, double q) const noexcept {
    hjb_candidate::Evaluation out{};
    if (std::fegetround() != FE_TONEAREST) {
        out.status = Status::invalid;
        return out;
    }
    if (!ready()) {
        out.status = Status::wrong_state;
        return out;
    }
    if (c.mapping_version != context_.mapping_version || c.basis.quality != Quality::valid) {
        out.status = Status::incompatible;
        return out;
    }
    if (c.basis != context_.basis || c.observation_event != context_.observation_event ||
        c.latest_publication_event != context_.latest_publication_event) {
        out.status = Status::stale;
        return out;
    }
    if (c.now.value < context_.now.value) {
        out.status = Status::future;
        return out;
    }
    if (c.now.value > result_.reference_until.value || c.now.value > plan_.end.value) {
        out.status = Status::stale;
        return out;
    }
    if (at.value < plan_.start.value) {
        out.status = Status::future;
        return out;
    }
    if (at.value < c.now.value || at.value > plan_.end.value) {
        out.status = Status::stale;
        return out;
    }
    return hjb_candidate::evaluate(grid_, static_cast<double>(at.value - plan_.start.value) / 1e9,
                                   q);
}
} // namespace research::hjb_reference
