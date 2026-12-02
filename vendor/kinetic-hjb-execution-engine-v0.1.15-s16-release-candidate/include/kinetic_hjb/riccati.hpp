#pragma once

#include "kinetic_hjb/types.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace kinetic_hjb::detail {

#if defined(__clang__) || defined(__GNUC__)
#define KINETIC_HJB_ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define KINETIC_HJB_ALWAYS_INLINE inline
#endif

template <std::size_t NumSteps> struct alignas(cache_line_size) RiccatiSnapshot final {
    static_assert(NumSteps >= 2, "Riccati grid requires at least two nodes");

    std::array<double, NumSteps> a{};
    double eta_kin{};
    double inverse_two_eta{};
    double macro_volatility{};
    std::uint64_t timestamp_ns{};
    std::uint64_t generation{};
};

[[nodiscard]] inline bool is_valid_state(const KineticState& state) noexcept {
    return is_finite_non_negative(state.rho_lob) && is_finite(state.trace_sigma_lob) &&
           is_finite_non_negative(state.macro_volatility);
}

[[nodiscard]] inline double compute_eta_kin(const EngineConfig& config,
                                            const KineticState& state) noexcept {
    const double turbulence = state.trace_sigma_lob > 0.0 ? state.trace_sigma_lob : 0.0;
    const double density = state.rho_lob > config.rho_min ? state.rho_lob : config.rho_min;
    const double multiplier = 1.0 + config.alpha * turbulence;

    if (!is_finite_positive(multiplier)) {
        return config.eta_max;
    }

    const double friction = config.eta_0 * multiplier / density;
    if (!is_finite_positive(friction) || friction >= config.eta_max) {
        return config.eta_max;
    }
    if (friction <= config.eta_min) {
        return config.eta_min;
    }
    return friction;
}

[[nodiscard]] inline double riccati_rhs(double a, double risk_term,
                                        double inverse_two_eta) noexcept {
    return risk_term - (a * a) * inverse_two_eta;
}

[[nodiscard]] KINETIC_HJB_ALWAYS_INLINE bool rk4_step(double current, double dt, double risk_term,
                                                      double inverse_two_eta,
                                                      double& next) noexcept {
    const double k1 = riccati_rhs(current, risk_term, inverse_two_eta);
    const double k2 = riccati_rhs(current + 0.5 * dt * k1, risk_term, inverse_two_eta);
    const double k3 = riccati_rhs(current + 0.5 * dt * k2, risk_term, inverse_two_eta);
    const double k4 = riccati_rhs(current + dt * k3, risk_term, inverse_two_eta);

    next = current + (dt / 6.0) * (k1 + 2.0 * k2 + 2.0 * k3 + k4);
    return is_finite_positive(next);
}

template <std::size_t Index, std::size_t NumSteps>
[[nodiscard]] KINETIC_HJB_ALWAYS_INLINE bool
fill_riccati_grid(RiccatiSnapshot<NumSteps>& snapshot, double dt, double risk_term) noexcept {
    if constexpr (Index == NumSteps) {
        return true;
    } else {
        double next{};
        if (!rk4_step(snapshot.a[Index - 1], dt, risk_term, snapshot.inverse_two_eta, next)) {
            return false;
        }
        snapshot.a[Index] = next;
        return fill_riccati_grid<Index + 1>(snapshot, dt, risk_term);
    }
}

template <std::size_t NumSteps>
[[nodiscard]] inline bool
initialize_snapshot(const EngineConfig& config, double eta_kin, double macro_volatility,
                    std::uint64_t timestamp_ns, std::uint64_t generation,
                    RiccatiSnapshot<NumSteps>& snapshot, double& risk_term, double& dt) noexcept {
    if (!is_finite_positive(eta_kin) || !is_finite_non_negative(macro_volatility)) {
        return false;
    }

    snapshot.eta_kin = eta_kin;
    snapshot.inverse_two_eta = 0.5 / snapshot.eta_kin;
    snapshot.macro_volatility = macro_volatility;
    snapshot.timestamp_ns = timestamp_ns;
    snapshot.generation = generation;
    snapshot.a[0] = 2.0 * config.terminal_penalty;

    const double sigma_squared = macro_volatility * macro_volatility;
    risk_term = 2.0 * config.risk_aversion * sigma_squared;
    dt = config.time_horizon_seconds / static_cast<double>(NumSteps - 1);

    if (!is_finite_positive(snapshot.a[0]) || !is_finite_non_negative(risk_term) ||
        !is_finite_positive(dt)) {
        return false;
    }

    return true;
}

template <std::size_t NumSteps>
[[nodiscard]] inline bool build_rk4_snapshot_from_coefficients(
    const EngineConfig& config, double eta_kin, double macro_volatility, std::uint64_t timestamp_ns,
    std::uint64_t generation, RiccatiSnapshot<NumSteps>& snapshot) noexcept {
    double risk_term{};
    double dt{};
    if (!initialize_snapshot(config, eta_kin, macro_volatility, timestamp_ns, generation, snapshot,
                             risk_term, dt)) {
        return false;
    }
    return fill_riccati_grid<1>(snapshot, dt, risk_term);
}

template <std::size_t Index, std::size_t NumSteps>
[[nodiscard]] KINETIC_HJB_ALWAYS_INLINE bool
fill_exact_grid(RiccatiSnapshot<NumSteps>& snapshot, double risk_term, double dt,
                double equilibrium, double flow) noexcept {
    if constexpr (Index == NumSteps) {
        return true;
    } else {
        const double current = snapshot.a[Index - 1];
        double next{};
        if (risk_term == 0.0) {
            next = current / (1.0 + current * snapshot.inverse_two_eta * dt);
        } else {
            next = equilibrium * (current + equilibrium * flow) / (equilibrium + current * flow);
        }
        if (!is_finite_positive(next)) {
            return false;
        }
        snapshot.a[Index] = next;
        return fill_exact_grid<Index + 1>(snapshot, risk_term, dt, equilibrium, flow);
    }
}

template <std::size_t NumSteps>
[[nodiscard]] inline bool build_exact_snapshot_from_coefficients(
    const EngineConfig& config, double eta_kin, double macro_volatility, std::uint64_t timestamp_ns,
    std::uint64_t generation, RiccatiSnapshot<NumSteps>& snapshot) noexcept {
    double risk_term{};
    double dt{};
    if (!initialize_snapshot(config, eta_kin, macro_volatility, timestamp_ns, generation, snapshot,
                             risk_term, dt)) {
        return false;
    }

    double equilibrium{};
    double flow{};
    if (risk_term > 0.0) {
        equilibrium = std::sqrt(risk_term / snapshot.inverse_two_eta);
        const double decay = std::sqrt(risk_term * snapshot.inverse_two_eta);
        flow = std::tanh(decay * dt);
        if (!is_finite_positive(equilibrium) || !is_finite_positive(decay) ||
            !is_finite_non_negative(flow)) {
            return false;
        }
    }
    return fill_exact_grid<1>(snapshot, risk_term, dt, equilibrium, flow);
}

template <SolverMethod Method, std::size_t NumSteps>
[[nodiscard]] inline bool build_snapshot_from_coefficients(
    const EngineConfig& config, double eta_kin, double macro_volatility, std::uint64_t timestamp_ns,
    std::uint64_t generation, RiccatiSnapshot<NumSteps>& snapshot) noexcept {
    static_assert(Method == SolverMethod::rk4 || Method == SolverMethod::exact_frozen_coefficients);
    if constexpr (Method == SolverMethod::rk4) {
        return build_rk4_snapshot_from_coefficients(config, eta_kin, macro_volatility, timestamp_ns,
                                                    generation, snapshot);
    } else {
        return build_exact_snapshot_from_coefficients(config, eta_kin, macro_volatility,
                                                      timestamp_ns, generation, snapshot);
    }
}

template <std::size_t NumSteps>
[[nodiscard]] inline bool build_riccati_snapshot_from_coefficients(
    const EngineConfig& config, double eta_kin, double macro_volatility, std::uint64_t timestamp_ns,
    std::uint64_t generation, RiccatiSnapshot<NumSteps>& snapshot) noexcept {
    return build_snapshot_from_coefficients<SolverMethod::rk4>(config, eta_kin, macro_volatility,
                                                               timestamp_ns, generation, snapshot);
}

template <std::size_t NumSteps>
[[nodiscard]] inline bool
build_riccati_snapshot(const EngineConfig& config, const KineticState& state,
                       std::uint64_t generation, RiccatiSnapshot<NumSteps>& snapshot) noexcept {
    if (!is_valid_state(state)) {
        return false;
    }
    return build_riccati_snapshot_from_coefficients(config, compute_eta_kin(config, state),
                                                    state.macro_volatility, state.timestamp_ns,
                                                    generation, snapshot);
}

template <SolverMethod Method, std::size_t NumSteps>
[[nodiscard]] inline bool build_snapshot(const EngineConfig& config, const KineticState& state,
                                         std::uint64_t generation,
                                         RiccatiSnapshot<NumSteps>& snapshot) noexcept {
    if (!is_valid_state(state)) {
        return false;
    }
    return build_snapshot_from_coefficients<Method>(config, compute_eta_kin(config, state),
                                                    state.macro_volatility, state.timestamp_ns,
                                                    generation, snapshot);
}

template <std::size_t NumSteps>
[[nodiscard]] inline double interpolate_a(const RiccatiSnapshot<NumSteps>& snapshot,
                                          double current_time,
                                          double time_horizon_seconds) noexcept {
    if (current_time <= 0.0) {
        return snapshot.a[NumSteps - 1];
    }
    if (current_time >= time_horizon_seconds) {
        return snapshot.a[0];
    }

    const double tau = time_horizon_seconds - current_time;
    const double scaled = tau * static_cast<double>(NumSteps - 1) / time_horizon_seconds;
    const auto lower = static_cast<std::size_t>(scaled);
    const double weight = scaled - static_cast<double>(lower);
    return snapshot.a[lower] + weight * (snapshot.a[lower + 1] - snapshot.a[lower]);
}

} // namespace kinetic_hjb::detail

#undef KINETIC_HJB_ALWAYS_INLINE
