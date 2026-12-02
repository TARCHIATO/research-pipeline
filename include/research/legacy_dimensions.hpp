#pragma once
#include "FilteredMartingaleEngine.h"
#include "kinetic/features/FeatureEngine.h"
#include "research/dimensional.hpp"
#include "research/legacy_m5.hpp"
#include "research/variance_window.hpp"
#include <cmath>
#include <limits>
namespace research::dimensional {
enum class StressConvention : std::uint8_t { unknown, dimensionless_diagnostic };
struct NativeUnitContract final {
    std::uint32_t schema{contract_schema};
    std::uint64_t experiment{};
    Identity identity{};
    Price tick{};
    Quantity lot{};
    double window_ticks{};
    TradingYearSeconds year{};
    AbsoluteSigma maximum_sigma{};
    Duration maximum_age{};
    bool shared_monotonic_ns{};
    StressConvention stress_convention{StressConvention::unknown};
};
struct MacroInput final {
    Stamp basis{};
    std::uint64_t experiment{};
    Price spot{};
    macro_scale_bridge::KineticState state{};
};
struct MicroConversion final {
    MacroInput value{};
    DepthDensities density{};
    Status status{Status::invalid};
    [[nodiscard]] explicit operator bool() const noexcept {
        return status == Status::ok;
    }
};
struct HjbConversion final {
    kinetic_hjb::KineticState value{};
    SigmaConversion volatility{};
    FrictionAudit friction{};
    Status status{Status::invalid};
    [[nodiscard]] explicit operator bool() const noexcept {
        return status == Status::ok;
    }
};
struct VerifiedHjbConversion final {
    HjbConversion conversion{};
    VarianceWindowAssessment window{};
    Status status{Status::invalid};
    [[nodiscard]] explicit operator bool() const noexcept {
        return status == Status::ok;
    }
};
[[nodiscard]] inline HjbCoefficients coefficients(const kinetic_hjb::EngineConfig& c) noexcept {
    return {c.eta_0,   c.alpha,   c.risk_aversion, c.time_horizon_seconds, c.terminal_penalty,
            c.rho_min, c.eta_min, c.eta_max};
}
[[nodiscard]] inline Result<kinetic_hjb::EngineConfig> rescale_config(kinetic_hjb::EngineConfig c,
                                                                      UnitScale scale) noexcept {
    const auto converted = rescale_coefficients(coefficients(c), scale);
    if (!converted)
        return {{}, converted.status};
    c.risk_aversion = converted.value.risk_aversion;
    c.terminal_penalty = converted.value.terminal_penalty;
    c.rho_min = converted.value.rho_min;
    c.eta_min = converted.value.eta_min;
    c.eta_max = converted.value.eta_max;
    return {c, Status::ok};
}
// Immutable, stateless conversion boundary. Stream sequencing and producer
// restart remain owned by the caller; it must pair each native output with the
// exact input envelope, never with the latest quote from another observation.
class NativeDimensionBridge final {
    NativeUnitContract contract_{};
    [[nodiscard]] Status check(const Stamp& stamp, Time now) const noexcept {
        const auto& c = contract_;
        if (c.schema != contract_schema || c.experiment == 0 || c.identity.session == 0 ||
            c.identity.generation == 0 || c.identity.instrument == 0 || c.tick.value <= 0 ||
            c.lot.value <= 0 || !std::isfinite(c.window_ticks) || c.window_ticks <= 0 ||
            !std::isfinite(c.year.value) || c.year.value <= 0 ||
            !std::isfinite(c.maximum_sigma.value) || c.maximum_sigma.value <= 0 ||
            c.maximum_age.value == 0)
            return Status::invalid;
        if (!c.shared_monotonic_ns ||
            c.stress_convention != StressConvention::dimensionless_diagnostic)
            return Status::unavailable;
        if (stamp.identity != c.identity)
            return Status::incompatible;
        if (stamp.sequence == 0 || stamp.quality != Quality::valid || stamp.exchange.value == 0)
            return Status::invalid;
        if (stamp.exchange.value > stamp.available.value || stamp.available.value > now.value)
            return Status::future;
        if (now.value - stamp.exchange.value > c.maximum_age.value)
            return Status::stale;
        if (stamp.exchange.value >
            static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return Status::overflow;
        return Status::ok;
    }

  public:
    explicit NativeDimensionBridge(NativeUnitContract contract) noexcept : contract_(contract) {}
    // Qualified observation path: never invent a mid from a one-sided book.
    // Half-micro prices need a finer price representation and fail explicitly.
    [[nodiscard]] MicroConversion micro_quote(const kinetic::features::FeatureSnapshot& features,
                                              const Observation& quote, DimensionlessStress stress,
                                              RelativeAnnualSigma implied,
                                              Time now) const noexcept {
        MicroConversion out{};
        if (quote.bid.value <= 0 || quote.ask.value <= 0 || quote.bid_size.value <= 0 ||
            quote.ask_size.value <= 0 || features.bid_depth <= 0 || features.ask_depth <= 0) {
            out.status = Status::unavailable;
            return out;
        }
        if (quote.ask.value < quote.bid.value)
            return out;
        const auto difference = quote.ask.value - quote.bid.value;
        if (difference % 2 != 0) {
            out.status = Status::unsupported;
            return out;
        }
        return micro(features, quote.stamp, {quote.bid.value + difference / 2}, stress, implied,
                     now);
    }
    [[nodiscard]] const NativeUnitContract& contract() const noexcept {
        return contract_;
    }
    [[nodiscard]] MicroConversion micro(const kinetic::features::FeatureSnapshot& features,
                                        Stamp stamp, Price mid, DimensionlessStress stress,
                                        RelativeAnnualSigma implied, Time now) const noexcept {
        MicroConversion out{};
        out.status = check(stamp, now);
        if (out.status != Status::ok)
            return out;
        if (!features.valid || mid.value <= 0 || !std::isfinite(stress.value) || stress.value < 0 ||
            !std::isfinite(implied.value) || implied.value < 0) {
            out.status = Status::invalid;
            return out;
        }
        const auto rho = depth_densities(features.bid_depth, features.ask_depth, contract_.tick,
                                         contract_.lot, contract_.window_ticks);
        if (!rho) {
            out.status = rho.status;
            return out;
        }
        out.density = rho.value;
        out.value = {stamp,
                     contract_.experiment,
                     mid,
                     {.mid_price = currency(mid),
                      .rho_bid = rho.value.bid.value,
                      .rho_ask = rho.value.ask.value,
                      .tr_sigma_lob = stress.value,
                      .implied_vol = implied.value,
                      .timestamp_ns = static_cast<std::int64_t>(stamp.exchange.value)}};
        return out;
    }
    [[nodiscard]] HjbConversion macro(const macro_scale_bridge::MacroSignal& signal,
                                      const MacroInput& input, TradingYearSeconds engine_year,
                                      const kinetic_hjb::EngineConfig& config,
                                      Time now) const noexcept {
        HjbConversion out{};
        out.status = check(input.basis, now);
        if (out.status != Status::ok)
            return out;
        if (input.experiment != contract_.experiment || engine_year != contract_.year ||
            input.state.timestamp_ns != static_cast<std::int64_t>(input.basis.exchange.value) ||
            signal.timestamp_ns != input.state.timestamp_ns || input.spot.value <= 0 ||
            input.state.mid_price != currency(input.spot)) {
            out.status = Status::incompatible;
            return out;
        }
        if (signal.status != macro_scale_bridge::EngineStatus::READY) {
            out.status = Status::unavailable;
            return out;
        }
        if (!std::isfinite(signal.tau_star_ms) || signal.tau_star_ms <= 0 ||
            !std::isfinite(signal.mu_macro) || !std::isfinite(signal.delta_sigma) ||
            !std::isfinite(signal.discrepancy)) {
            out.status = Status::invalid;
            return out;
        }
        const double rho = input.state.rho_bid + input.state.rho_ask;
        if (!std::isfinite(input.state.rho_bid) || input.state.rho_bid < 0 ||
            !std::isfinite(input.state.rho_ask) || input.state.rho_ask < 0 || !std::isfinite(rho)) {
            out.status = Status::invalid;
            return out;
        }
        out.volatility = convert_sigma(input.spot, {signal.sigma_realized}, contract_.year,
                                       contract_.maximum_sigma);
        if (out.volatility.status != Status::ok) {
            out.status = out.volatility.status;
            return out;
        }
        out.friction = friction_audit(coefficients(config), {rho}, {input.state.tr_sigma_lob},
                                      out.volatility.sigma);
        if (out.friction.status != Status::ok) {
            out.status = out.friction.status;
            return out;
        }
        out.value = {.rho_lob = rho,
                     .trace_sigma_lob = input.state.tr_sigma_lob,
                     .macro_volatility = out.volatility.sigma.value,
                     .timestamp_ns = input.basis.exchange.value};
        return out;
    }
};
template <std::size_t Nodes = 64> class DimensionedM5 final {
    static kinetic_hjb::EngineConfig effective_config(const NativeUnitContract& c,
                                                      kinetic_hjb::EngineConfig config) noexcept {
        config.max_state_age_ns = std::min(config.max_state_age_ns, c.maximum_age.value);
        return config;
    }
    NativeDimensionBridge bridge_;
    kinetic_hjb::EngineConfig config_{};
    GuardedM5<Nodes> engine_;

  public:
    DimensionedM5(NativeUnitContract contract, kinetic_hjb::EngineConfig config)
        : bridge_(contract), config_(effective_config(contract, config)), engine_(config_) {}
    void invalidate() noexcept {
        engine_.invalidate();
    }
    [[nodiscard]] VerifiedHjbConversion
    update_verified(const macro_scale_bridge::MacroSignal& signal, const MacroInput& basis,
                    TradingYearSeconds engine_year, const VarianceWindowEvidence& evidence,
                    const VarianceWindowPolicy& policy, Time now) noexcept {
        VerifiedHjbConversion out{};
        out.conversion = bridge_.macro(signal, basis, engine_year, config_, now);
        if (!out.conversion) {
            engine_.invalidate();
            out.status = out.conversion.status;
            return out;
        }
        if (evidence.end != basis.basis.exchange) {
            engine_.invalidate();
            out.status = Status::incompatible;
            return out;
        }
        out.window = assess_variance_window({signal.sigma_realized}, engine_year, evidence, policy);
        if (!out.window) {
            engine_.invalidate();
            out.status = out.window.status;
            return out;
        }
        out.conversion = update(signal, basis, engine_year, now);
        out.status = out.conversion.status;
        return out;
    }
    [[nodiscard]] HjbConversion update(const macro_scale_bridge::MacroSignal& signal,
                                       const MacroInput& basis, TradingYearSeconds engine_year,
                                       Time now) noexcept {
        auto out = bridge_.macro(signal, basis, engine_year, config_, now);
        if (!out) {
            engine_.invalidate();
            return out;
        }
        if (engine_.update(out.value, now) != kinetic_hjb::UpdateResult::published)
            out.status = Status::unavailable;
        return out;
    }
    [[nodiscard]] Result<kinetic_hjb::RateEvaluation> rate(double inventory, double elapsed,
                                                           Time now) const noexcept {
        return engine_.rate(inventory, elapsed, now);
    }
};
} // namespace research::dimensional
