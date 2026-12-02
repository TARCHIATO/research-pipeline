#pragma once

#include "kinetic/features/FeatureEngine.h"

#include <cstdint>

namespace kinetic::signal {

enum class SignalStatus : std::uint8_t {
    Valid = 0,
    Warmup = 1,
    Stale = 2,
    ResyncRequired = 3,
    NumericInvalid = 4,
    LowLiquidity = 5,
    InvalidTime = 6,
};

struct SignalInput final {
    features::FeatureSnapshot features{};
    float drift{};
    float pressure{};
    float risk_input{};
    std::uint64_t kinetic_sequence{};
    std::uint64_t event_ts_ns{};
    std::uint64_t now_ts_ns{};
    std::uint64_t warmup_events{};
    bool resync_required{false};
};

struct SignalOutput final {
    SignalStatus status{SignalStatus::NumericInvalid};
    float direction{};
    float liquidity{};
    float risk{};
    std::uint64_t kinetic_sequence{};
};

struct SignalParameters final {
    std::uint64_t warmup_events{100U};
    std::uint64_t stale_after_ns{5'000'000U};
    float minimum_depth{1.0F};
};

class DeterministicSignal final {
public:
    explicit DeterministicSignal(SignalParameters parameters = {}) noexcept
        : parameters_(parameters) {}

    [[nodiscard]] SignalOutput evaluate(const SignalInput& input) const noexcept;

private:
    SignalParameters parameters_{};
};

}  // namespace kinetic::signal
