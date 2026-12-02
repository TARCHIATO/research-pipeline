#pragma once
#include "research/strategy.hpp"
namespace research {
// Zero retains the historical cancel-on-degradation policy. Positive durations
// retain only aggregate reductions, anchored to the current quote, never to a timer.
struct FallbackConfig final {
    Duration reducing_hold{};
};
struct ExposureEnvelope final {
    Quantity minimum{}, maximum{};
    Status status{Status::ok};
    bool buy_reduces{}, sell_reduces{};
};
[[nodiscard]] inline ExposureEnvelope exposure_envelope(const Account& a) noexcept {
    ExposureEnvelope r{};
    if (a.pending_buy.value < 0 || a.pending_sell.value < 0) {
        r.status = Status::invalid;
        return r;
    }
    if (!checked_sub(a.position.value, a.pending_sell.value, r.minimum.value) ||
        !checked_add(a.position.value, a.pending_buy.value, r.maximum.value)) {
        r.status = Status::overflow;
        return r;
    }
    r.sell_reduces = a.position.value > 0 && r.minimum.value >= 0;
    r.buy_reduces = a.position.value < 0 && r.maximum.value <= 0;
    return r;
}
[[nodiscard]] inline bool aggregate_reduction(const Account& a, Side side) noexcept {
    const auto r = exposure_envelope(a);
    return r.status == Status::ok && (side == Side::buy ? r.buy_reduces : r.sell_reduces);
}
enum class SafetyCause : std::uint32_t {
    configuration = 1,
    clock = 2,
    quote = 4,
    target = 8,
    native = 16,
    accounting = 32,
    epoch = 64,
    parent = 128,
    capital = 256,
    drawdown = 512,
    cancellation = 1024,
    service = 2048,
    transport = 4096,
    boot = 8192
};
struct SafetyState final {
    Time evaluated{}, soft_until{}, hold_until{}, dependency_until{};
    Duration quote_age{};
    Permission permission{};
    ExposureEnvelope exposure{};
    std::uint32_t causes{};
    bool quote_known{}, hold_reductions{}, drawdown_latched{};
};
} // namespace research
