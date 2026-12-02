#include "kinetic/signal/DeterministicSignal.h"

#include <cassert>

int main() {
    kinetic::signal::SignalParameters parameters{};
    parameters.warmup_events = 2U;
    parameters.stale_after_ns = 100U;
    parameters.minimum_depth = 1.0F;
    kinetic::signal::DeterministicSignal generator(parameters);

    kinetic::signal::SignalInput input{};
    input.features.bid_depth = 8.0F;
    input.features.ask_depth = 4.0F;
    input.features.imbalance = 1.0F / 3.0F;
    input.features.valid = true;
    input.drift = 0.2F;
    input.pressure = 0.1F;
    input.risk_input = 0.2F;
    input.kinetic_sequence = 9U;
    input.event_ts_ns = 1000U;
    input.now_ts_ns = 1050U;

    auto output = generator.evaluate(input);
    assert(output.status == kinetic::signal::SignalStatus::Warmup);
    input.warmup_events = 2U;
    output = generator.evaluate(input);
    assert(output.status == kinetic::signal::SignalStatus::Valid);
    assert(output.direction > 0.2F);
    assert(output.liquidity > 0.0F && output.liquidity <= 100.0F);
    assert(output.risk > 0.0F && output.risk <= 100.0F);

    input.now_ts_ns = 1200U;
    output = generator.evaluate(input);
    assert(output.status == kinetic::signal::SignalStatus::Stale);
    input.now_ts_ns = 900U;
    output = generator.evaluate(input);
    assert(output.status == kinetic::signal::SignalStatus::InvalidTime);
    input.now_ts_ns = 1050U;
    input.resync_required = true;
    output = generator.evaluate(input);
    assert(output.status == kinetic::signal::SignalStatus::ResyncRequired);
    input.resync_required = false;
    input.features.valid = false;
    output = generator.evaluate(input);
    assert(output.status == kinetic::signal::SignalStatus::NumericInvalid);
    input.features.valid = true;
    input.features.bid_depth = 0.0F;
    input.features.ask_depth = 0.0F;
    output = generator.evaluate(input);
    assert(output.status == kinetic::signal::SignalStatus::LowLiquidity);
    return 0;
}
