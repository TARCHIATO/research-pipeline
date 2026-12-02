#include "research/dimensional.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace research::dimensional {
namespace {
bool positive(double x) noexcept {
    return std::isfinite(x) && x > 0;
}
bool nonnegative(double x) noexcept {
    return std::isfinite(x) && x >= 0;
}
bool narrow(long double x, double& out) noexcept {
    if (!std::isfinite(x) || x < 0 || x > std::numeric_limits<double>::max())
        return false;
    out = static_cast<double>(x);
    return std::isfinite(out) && (x == 0 || out > 0);
}
} // namespace
SigmaConversion convert_sigma(Price spot, RelativeAnnualSigma sigma, TradingYearSeconds year,
                              AbsoluteSigma maximum) noexcept {
    SigmaConversion out{};
    out.audit.raw = sigma.value;
    if (spot.value <= 0 || !nonnegative(sigma.value) || !positive(year.value) ||
        !positive(maximum.value))
        return out;
    double value{};
    const long double price = static_cast<long double>(spot.value) / money_scale;
    if (!narrow(price * sigma.value / std::sqrt(static_cast<long double>(year.value)), value) ||
        (sigma.value > 0 && value == 0)) {
        out.status = Status::overflow;
        return out;
    }
    out.audit.converted = value;
    out.audit.transformed = true;
    if (value > maximum.value) {
        out.status = Status::infeasible;
        return out;
    }
    out.sigma = {value};
    out.audit.used = value;
    out.status = Status::ok;
    return out;
}
Result<DensityMetrics> convert_density(std::span<const float> input, std::span<double> output,
                                       Price tick, Quantity lot, double dx) noexcept {
    if (input.empty() || input.size() != output.size() || tick.value <= 0 || lot.value <= 0 ||
        !positive(dx))
        return {};
    if (input.size() > 256)
        return {{}, Status::capacity};
    const long double step = static_cast<long double>(tick.value) / money_scale;
    const long double jacobian = static_cast<long double>(lot.value) / step;
    long double native{}, assets{}, integrated{};
    double maximum{};
    for (const float rho : input) {
        if (!nonnegative(rho))
            return {};
        double converted{};
        if (!narrow(static_cast<long double>(rho) * jacobian, converted) ||
            (rho > 0 && converted == 0))
            return {{}, Status::overflow};
        native += static_cast<long double>(rho) * dx;
        assets += static_cast<long double>(rho) * dx * lot.value;
        integrated += static_cast<long double>(converted) * (step * dx);
        maximum = std::max(maximum, converted);
    }
    DensityMetrics metrics{};
    if (!narrow(native, metrics.native_mass) || !narrow(assets, metrics.asset_mass) ||
        !narrow(integrated, metrics.integrated_asset_mass))
        return {{}, Status::overflow};
    if (maximum > 0 &&
        (metrics.native_mass == 0 || metrics.asset_mass == 0 || metrics.integrated_asset_mass == 0))
        return {{}, Status::overflow};
    metrics.maximum_price_density = maximum;
    for (std::size_t i = 0; i < input.size(); ++i)
        output[i] = static_cast<double>(static_cast<long double>(input[i]) * jacobian);
    return {metrics, Status::ok};
}
Result<DepthDensities> depth_densities(double bid, double ask, Price tick, Quantity lot,
                                       double window) noexcept {
    if (!nonnegative(bid) || !nonnegative(ask) || tick.value <= 0 || lot.value <= 0 ||
        !positive(window))
        return {};
    const long double width = static_cast<long double>(tick.value) / money_scale * window;
    const long double jacobian = static_cast<long double>(lot.value) / width;
    if (!std::isfinite(width) || width <= 0 || !std::isfinite(jacobian) || jacobian <= 0)
        return {{}, Status::overflow};
    DepthDensities out{};
    if (!narrow(bid * jacobian, out.bid.value) || !narrow(ask * jacobian, out.ask.value) ||
        (bid > 0 && out.bid.value == 0) || (ask > 0 && out.ask.value == 0))
        return {{}, Status::overflow};
    out.bid_audit = {bid, out.bid.value, out.bid.value, true, false};
    out.ask_audit = {ask, out.ask.value, out.ask.value, true, false};
    return {out, Status::ok};
}
bool valid_coefficients(const HjbCoefficients& c) noexcept {
    return positive(c.eta0) && nonnegative(c.alpha) && nonnegative(c.risk_aversion) &&
           positive(c.horizon_seconds) && positive(c.terminal_penalty) && positive(c.rho_min) &&
           positive(c.eta_min) && positive(c.eta_max) && c.eta_min <= c.eta_max;
}
Result<HjbCoefficients> rescale_coefficients(const HjbCoefficients& c, UnitScale s) noexcept {
    if (!valid_coefficients(c) || !positive(s.money) || !positive(s.quantity))
        return {};
    const long double cost = static_cast<long double>(s.money) / s.quantity / s.quantity;
    const long double density = static_cast<long double>(s.quantity) * s.quantity / s.money;
    auto out = c;
    if (!narrow(static_cast<long double>(c.risk_aversion) / s.money, out.risk_aversion) ||
        !narrow(c.terminal_penalty * cost, out.terminal_penalty) ||
        !narrow(c.rho_min * density, out.rho_min) || !narrow(c.eta_min * cost, out.eta_min) ||
        !narrow(c.eta_max * cost, out.eta_max) || !valid_coefficients(out) ||
        (c.risk_aversion > 0 && out.risk_aversion == 0))
        return {{}, Status::overflow};
    return {out, Status::ok};
}
FrictionAudit friction_audit(const HjbCoefficients& c, PriceDensity rho, DimensionlessStress stress,
                             AbsoluteSigma sigma) noexcept {
    FrictionAudit out{};
    out.density.raw = rho.value;
    out.stress.raw = stress.value;
    if (!valid_coefficients(c) || !nonnegative(rho.value) || !nonnegative(stress.value) ||
        !nonnegative(sigma.value))
        return out;
    const double used_rho = std::max(rho.value, c.rho_min);
    out.density = {rho.value, rho.value, used_rho, false, rho.value != used_rho};
    out.stress = {stress.value, stress.value, stress.value, false, false};
    // Mirror the native double operation order, including its overflow fallback.
    const double multiplier = 1.0 + c.alpha * stress.value;
    const double raw = c.eta0 * multiplier / used_rho;
    const double used = !positive(multiplier) || !positive(raw) || raw >= c.eta_max
                            ? c.eta_max
                            : std::max(raw, c.eta_min);
    out.eta = {raw, raw, used, false, raw != used};
    // Native M5 evaluates sigma^2 and 2*lambda*sigma^2 in double.
    const double squared = sigma.value * sigma.value;
    const double risk_term = 2.0 * c.risk_aversion * squared;
    if (!nonnegative(squared) || !nonnegative(risk_term) || (sigma.value > 0 && squared == 0) ||
        (c.risk_aversion > 0 && squared > 0 && risk_term == 0)) {
        out.status = Status::overflow;
        return out;
    }
    out.risk_coefficient = risk_term * .5;
    out.status = Status::ok;
    return out;
}
} // namespace research::dimensional
