#pragma once

#include <cstddef>

namespace klsv {

/** Contract and market inputs for one European call valuation. */
struct FinancialParams {
    double spot{};     ///< Current underlying price.
    double strike{};   ///< European call strike.
    double maturity{}; ///< Time to maturity in years.
    double rate{};     ///< Continuously compounded risk-free rate.
};

/** Stochastic-variance inputs of the K-LSV diffusion. */
struct VarianceParams {
    double initial_variance{};  ///< Variance at valuation time.
    double mean_reversion{};    ///< Heston mean-reversion speed kappa.
    double long_run_variance{}; ///< Long-run variance level.
    double vol_of_vol{};        ///< Volatility of variance xi.
    double correlation{};       ///< Brownian correlation in [-1,1].
};

/** Parameters mapping LOB density to the local leverage multiplier. */
struct LiquidityParams {
    double sigma0{};     ///< Numerator of the local leverage mapping.
    double epsilon{};    ///< Strictly positive liquidity regularizer.
    double half_width{}; ///< Half-width Delta of the LOB integration window.
    double sigma_min{};  ///< Lower clamp for the local multiplier.
    double sigma_max{};  ///< Upper clamp for the local multiplier.
};

/** Spatial and temporal resolution. Zero domain maxima select ADR defaults. */
struct GridConfig {
    std::size_t s_nodes{200U};    ///< Number of spot nodes.
    std::size_t v_nodes{100U};    ///< Number of variance nodes.
    std::size_t time_steps{100U}; ///< Number of global time steps.
    double s_max{};               ///< Spot-domain maximum; zero selects 4*K.
    double v_max{};               ///< Variance-domain maximum; zero selects the ADR rule.
};

/** Complete immutable parameter bundle accepted by CraigSneydSolver. */
struct KLSVParams {
    FinancialParams financial; ///< Contract and market inputs.
    VarianceParams variance;   ///< Stochastic-variance inputs.
    LiquidityParams liquidity; ///< LOB-to-volatility mapping inputs.
    GridConfig grid;           ///< Spatial and temporal discretization.

    /** Throws std::invalid_argument when an invariant is violated. */
    void validate() const;

    /** Returns the configured spot maximum or the 4*K default. */
    [[nodiscard]] double resolved_s_max() const noexcept;
    /** Returns the configured variance maximum or the ADR default. */
    [[nodiscard]] double resolved_v_max() const noexcept;
};

} // namespace klsv
