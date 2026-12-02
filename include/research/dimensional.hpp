#pragma once
#include "research/units.hpp"
#include <array>
#include <span>
namespace research::dimensional {
inline constexpr std::uint32_t contract_schema = 1;
using RelativeAnnualSigma = Scalar<struct RelativeAnnualSigmaTag, double>;
using AbsoluteSigma = Scalar<struct AbsoluteSigmaTag, double>;
using TradingYearSeconds = Scalar<struct TradingYearSecondsTag, double>;
using PriceDensity = Scalar<struct PriceDensityTag, double>;
using DimensionlessStress = Scalar<struct DimensionlessStressTag, double>;
struct NumericAudit final {
    double raw{}, converted{}, used{};
    bool transformed{}, bounded{};
};
struct SigmaConversion final {
    AbsoluteSigma sigma{};
    NumericAudit audit{};
    Status status{Status::invalid};
};
struct DensityMetrics final {
    double native_mass{}, asset_mass{}, integrated_asset_mass{}, maximum_price_density{};
};
struct DepthDensities final {
    PriceDensity bid{}, ask{};
    NumericAudit bid_audit{}, ask_audit{};
};
struct HjbCoefficients final {
    double eta0{}, alpha{}, risk_aversion{}, horizon_seconds{}, terminal_penalty{}, rho_min{},
        eta_min{}, eta_max{};
};
struct UnitScale final {
    double money{}, quantity{};
};
struct FrictionAudit final {
    NumericAudit density{}, stress{}, eta{};
    double risk_coefficient{}; // lambda * sigma_abs^2
    Status status{Status::invalid};
};
[[nodiscard]] SigmaConversion convert_sigma(Price spot, RelativeAnnualSigma, TradingYearSeconds,
                                            AbsoluteSigma maximum) noexcept;
// Two passes: no output element is modified if validation fails. Input is at
// most one native M2 grid; caller provides separate output storage.
[[nodiscard]] Result<DensityMetrics> convert_density(std::span<const float>, std::span<double>,
                                                     Price tick, Quantity lot,
                                                     double dx_ticks) noexcept;
[[nodiscard]] Result<DepthDensities> depth_densities(double bid_lots, double ask_lots, Price tick,
                                                     Quantity lot, double window_ticks) noexcept;
[[nodiscard]] bool valid_coefficients(const HjbCoefficients&) noexcept;
[[nodiscard]] Result<HjbCoefficients> rescale_coefficients(const HjbCoefficients&,
                                                           UnitScale) noexcept;
[[nodiscard]] FrictionAudit friction_audit(const HjbCoefficients&, PriceDensity,
                                           DimensionlessStress, AbsoluteSigma) noexcept;
} // namespace research::dimensional
