#include "research/units.hpp"
#include <cmath>
#include <limits>
namespace research {
bool checked_add(std::int64_t a, std::int64_t b, std::int64_t& out) noexcept {
    return !__builtin_add_overflow(a, b, &out);
}
bool checked_sub(std::int64_t a, std::int64_t b, std::int64_t& out) noexcept {
    return !__builtin_sub_overflow(a, b, &out);
}
bool checked_mul(std::int64_t a, std::int64_t b, std::int64_t& out) noexcept {
    return !__builtin_mul_overflow(a, b, &out);
}
Result<Price> from_ticks(Ticks n, Price step) noexcept {
    std::int64_t out{};
    if (step.value <= 0 || n.value < 0)
        return {};
    if (!checked_mul(n.value, step.value, out))
        return {{}, Status::overflow};
    return {{out}, Status::ok};
}
Result<Ticks> to_ticks_exact(Price p, Price step) noexcept {
    if (step.value <= 0 || p.value < 0 || p.value % step.value != 0)
        return {};
    return {{p.value / step.value}, Status::ok};
}
Result<Quantity> from_lots(Lots n, Quantity step) noexcept {
    std::int64_t out{};
    if (step.value <= 0 || n.value < 0)
        return {};
    if (!checked_mul(n.value, step.value, out))
        return {{}, Status::overflow};
    return {{out}, Status::ok};
}
Result<Lots> to_lots_exact(Quantity q, Quantity step) noexcept {
    if (step.value <= 0 || q.value < 0 || q.value % step.value != 0)
        return {};
    return {{q.value / step.value}, Status::ok};
}
Result<Price> from_currency(double p) noexcept {
    // Bound BEFORE integer conversion; use the next lower representable
    // double because double(INT64_MAX) rounds to 2^63.
    const double scaled = p * static_cast<double>(money_scale);
    const double limit =
        std::nextafter(static_cast<double>(std::numeric_limits<std::int64_t>::max()), 0.0);
    if (!std::isfinite(scaled) || scaled < 0.0)
        return {};
    if (scaled > limit)
        return {{}, Status::overflow};
    return {{static_cast<std::int64_t>(std::round(scaled))}, Status::ok};
}
double currency(Price p) noexcept {
    return static_cast<double>(p.value) / static_cast<double>(money_scale);
}
double seconds(Duration d) noexcept {
    return static_cast<double>(d.value) * 1e-9;
}
Result<double> density_per_price(double rho, double tick) noexcept {
    if (!std::isfinite(rho) || rho < 0.0 || !std::isfinite(tick) || tick <= 0.0)
        return {};
    const double out = rho / tick;
    return std::isfinite(out) ? Result<double>{out, Status::ok}
                              : Result<double>{{}, Status::overflow};
}
Result<double> absolute_sigma_per_sqrt_second(double spot, double sigma, double year) noexcept {
    if (!std::isfinite(spot) || spot <= 0.0 || !std::isfinite(sigma) || sigma < 0.0 ||
        !std::isfinite(year) || year <= 0.0)
        return {};
    const double out = (spot / std::sqrt(year)) * sigma;
    return std::isfinite(out) ? Result<double>{out, Status::ok}
                              : Result<double>{{}, Status::overflow};
}
Result<Money> notional(Price p, Quantity q) noexcept {
    std::int64_t out{};
    if (p.value <= 0)
        return {};
    if (!checked_mul(p.value, q.value, out))
        return {{}, Status::overflow};
    return {{out}, Status::ok};
}
Result<Time> advance(Time t, Duration d) noexcept {
    if (d.value > std::numeric_limits<std::uint64_t>::max() - t.value)
        return {{}, Status::overflow};
    return {{t.value + d.value}, Status::ok};
}
} // namespace research
