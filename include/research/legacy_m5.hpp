#pragma once
#include "kinetic_hjb/engine.hpp"
#include "research/units.hpp"
#include <cmath>
namespace research {
// Single owner for this adapter. The frozen engine remains unmodified.
// macro_volatility MUST already be absolute currency/asset/sqrt(second).
template <std::size_t Nodes = 64> class GuardedM5 final {
    kinetic_hjb::HJBExecutionEngine<Nodes, kinetic_hjb::SolverMethod::exact_frozen_coefficients>
        engine_;
    Duration ttl_{};
    double horizon_{};
    bool usable_{};

  public:
    explicit GuardedM5(kinetic_hjb::EngineConfig c)
        : engine_(c), ttl_{c.max_state_age_ns}, horizon_(c.time_horizon_seconds) {}
    void invalidate() noexcept {
        usable_ = false;
    }
    [[nodiscard]] kinetic_hjb::UpdateResult update(const kinetic_hjb::KineticState& s,
                                                   Time now) noexcept {
        const auto status = engine_.try_update_friction(s, now.value);
        usable_ = status == kinetic_hjb::UpdateResult::published;
        return status;
    }
    [[nodiscard]] Result<kinetic_hjb::RateEvaluation> rate(double inventory, double elapsed_seconds,
                                                           Time now) const noexcept {
        if (!usable_)
            return {{}, Status::unavailable};
        if (!std::isfinite(inventory) || !std::isfinite(elapsed_seconds) || elapsed_seconds < 0.0 ||
            elapsed_seconds > horizon_)
            return {};
        const auto out = engine_.evaluate_optimal_rate(inventory, elapsed_seconds);
        if (out.metadata.timestamp_ns > now.value)
            return {{}, Status::future};
        if (ttl_.value == 0 || now.value - out.metadata.timestamp_ns > ttl_.value)
            return {{}, Status::stale};
        if (out.status != kinetic_hjb::RateEvaluationStatus::valid)
            return {};
        return {out, Status::ok};
    }
};
} // namespace research
