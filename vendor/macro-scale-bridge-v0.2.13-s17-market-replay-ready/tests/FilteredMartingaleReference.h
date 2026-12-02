#pragma once

#include "FilteredMartingaleEngine.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace macro_scale_bridge::reference {

class FilteredMartingaleReference final {
public:
    explicit FilteredMartingaleReference(EngineConfig config = {});

    [[nodiscard]] MacroSignal on_tick(const KineticState& state);
    void reset_session() noexcept;

    [[nodiscard]] const EngineConfig& config() const noexcept;
    [[nodiscard]] EngineDiagnostics diagnostics() const noexcept;
    [[nodiscard]] std::size_t history_size() const noexcept;

private:
    [[nodiscard]] bool valid_input(const KineticState& state) const noexcept;
    [[nodiscard]] MacroSignal invalid_signal(const KineticState& state) const noexcept;
    [[nodiscard]] MacroSignal not_ready_signal(
        const KineticState& state,
        EngineStatus status) const noexcept;
    [[nodiscard]] VolatilitySignal apply_volatility_cooldown(
        VolatilitySignal candidate) noexcept;
    void compact_history_if_needed();
    void clear_history() noexcept;

    EngineConfig config_{};
    EngineDiagnostics diagnostics_{};
    std::vector<double> log_prices_{};
    std::vector<std::int64_t> timestamps_{};
    std::uint64_t session_sample_count_{};
    VolatilitySignal volatility_state_{VolatilitySignal::NEUTRAL};
    std::uint32_t cooldown_remaining_{};
    bool volatility_initialized_{};
};

}  // namespace macro_scale_bridge::reference
