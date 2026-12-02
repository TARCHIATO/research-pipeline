#include "kinetic/signal/DeterministicSignal.h"

#include <algorithm>
#include <cmath>

namespace kinetic::signal {

namespace {

float clampUnit(const float value) noexcept {
    return std::clamp(value, -1.0F, 1.0F);
}

bool finite(const SignalInput& input) noexcept {
    return input.features.valid && std::isfinite(input.drift) &&
           std::isfinite(input.pressure) && std::isfinite(input.risk_input);
}

}  // namespace

SignalOutput DeterministicSignal::evaluate(const SignalInput& input) const noexcept {
    SignalOutput output{};
    output.kinetic_sequence = input.kinetic_sequence;
    if (input.resync_required) {
        output.status = SignalStatus::ResyncRequired;
        return output;
    }
    if (input.now_ts_ns < input.event_ts_ns) {
        output.status = SignalStatus::InvalidTime;
        return output;
    }
    if (input.now_ts_ns - input.event_ts_ns > parameters_.stale_after_ns) {
        output.status = SignalStatus::Stale;
        return output;
    }
    if (input.warmup_events < parameters_.warmup_events) {
        output.status = SignalStatus::Warmup;
        return output;
    }
    if (!finite(input)) {
        output.status = SignalStatus::NumericInvalid;
        return output;
    }

    const float total_depth = input.features.bid_depth + input.features.ask_depth;
    if (!(total_depth >= parameters_.minimum_depth)) {
        output.status = SignalStatus::LowLiquidity;
        return output;
    }

    output.direction = clampUnit(0.7F * input.features.imbalance +
                                 0.3F * std::tanh(input.drift));
    output.liquidity = std::clamp(100.0F * total_depth /
                                      (total_depth + parameters_.minimum_depth),
                                  0.0F, 100.0F);
    output.risk = std::clamp(50.0F + 50.0F * std::fabs(input.risk_input) +
                                 10.0F * std::fabs(input.pressure),
                             0.0F, 100.0F);
    output.status = SignalStatus::Valid;
    return output;
}

}  // namespace kinetic::signal
