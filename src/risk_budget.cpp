#include "research/risk_budget.hpp"
#include <algorithm>
#include <bit>
#include <limits>
namespace research::risk_budget {
Status validate(const Budget& b) noexcept {
    if (!b.id || !b.version || !b.identity.session || !b.identity.generation ||
        !b.identity.instrument || !b.risk_horizon.value || !b.liquidation_horizon.value ||
        !b.input_ttl.value || b.risk_money.value < 0 || b.stress_loss.value < 0 ||
        b.max_notional.value < 0 || !b.leverage_ppm || b.leverage_ppm > 100 * ppm ||
        b.concentration_ppm > b.leverage_ppm || b.top_participation_ppm > ppm ||
        b.volume_participation_ppm > ppm || b.max_position.value < 0 ||
        b.max_position.value > max_policy_quantity || b.max_short.value < 0 ||
        b.max_short.value > b.max_position.value || b.max_child.value <= 0 ||
        b.max_child.value > max_policy_quantity || b.max_cash_debt.value < 0 ||
        b.initial_margin_ppm > 10 * ppm || b.maintenance_margin_ppm > b.initial_margin_ppm ||
        b.capital_stress_ppm >= ppm)
        return Status::invalid;
    return Status::ok;
}
Result<StaticLimits> static_limits(const Budget& b) noexcept {
    if (validate(b) != Status::ok)
        return {};
    StaticLimits out{};
    out.risk = {b.max_position, b.max_notional, static_cast<double>(b.top_participation_ppm) / ppm};
    out.capital = {true,
                   b.max_short,
                   b.max_cash_debt,
                   b.initial_margin_ppm,
                   b.maintenance_margin_ppm,
                   b.capital_stress_ppm,
                   0};
    out.tracking.max_child = b.max_child;
    return {out, Status::ok};
}
Result<std::array<std::byte, image_size>> encode(const Budget& b) noexcept {
    if (validate(b) != Status::ok)
        return {};
    std::array<std::byte, image_size> out{};
    std::size_t at{};
    const auto put = [&](std::uint64_t x, unsigned n) {
        for (unsigned i = 0; i < n; ++i) {
            out[at++] = static_cast<std::byte>(x & 255U);
            x >>= 8;
        }
    };
    for (char c : "RPRISK01") {
        if (c)
            put(static_cast<unsigned char>(c), 1);
    }
    put(schema, 4);
    put(b.id, 8);
    put(b.version, 8);
    put(b.identity.session, 8);
    put(b.identity.generation, 8);
    put(b.identity.instrument, 4);
    for (auto x : {b.risk_horizon.value, b.liquidation_horizon.value, b.input_ttl.value})
        put(x, 8);
    for (auto x : {b.risk_money.value, b.stress_loss.value, b.max_notional.value})
        put(std::bit_cast<std::uint64_t>(x), 8);
    for (auto x :
         {b.leverage_ppm, b.concentration_ppm, b.top_participation_ppm, b.volume_participation_ppm})
        put(x, 4);
    for (auto x :
         {b.max_position.value, b.max_short.value, b.max_child.value, b.max_cash_debt.value})
        put(std::bit_cast<std::uint64_t>(x), 8);
    for (auto x : {b.initial_margin_ppm, b.maintenance_margin_ppm, b.capital_stress_ppm})
        put(x, 4);
    if (at != out.size())
        return {{}, Status::incompatible};
    return {out, Status::ok};
}
Result<Budget> decode(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() != image_size)
        return {{}, Status::incompatible};
    std::size_t at{};
    const auto get = [&](unsigned n) {
        std::uint64_t x{};
        for (unsigned i = 0; i < n; ++i)
            x |= static_cast<std::uint64_t>(std::to_integer<unsigned>(bytes[at++])) << (8 * i);
        return x;
    };
    for (char c : "RPRISK01")
        if (c && get(1) != static_cast<unsigned char>(c))
            return {{}, Status::incompatible};
    if (get(4) != schema)
        return {{}, Status::incompatible};
    Budget b{};
    b.id = get(8);
    b.version = get(8);
    b.identity.session = get(8);
    b.identity.generation = get(8);
    b.identity.instrument = static_cast<std::uint32_t>(get(4));
    b.risk_horizon = {get(8)};
    b.liquidation_horizon = {get(8)};
    b.input_ttl = {get(8)};
    b.risk_money = {std::bit_cast<std::int64_t>(get(8))};
    b.stress_loss = {std::bit_cast<std::int64_t>(get(8))};
    b.max_notional = {std::bit_cast<std::int64_t>(get(8))};
    b.leverage_ppm = static_cast<std::uint32_t>(get(4));
    b.concentration_ppm = static_cast<std::uint32_t>(get(4));
    b.top_participation_ppm = static_cast<std::uint32_t>(get(4));
    b.volume_participation_ppm = static_cast<std::uint32_t>(get(4));
    b.max_position = {std::bit_cast<std::int64_t>(get(8))};
    b.max_short = {std::bit_cast<std::int64_t>(get(8))};
    b.max_child = {std::bit_cast<std::int64_t>(get(8))};
    b.max_cash_debt = {std::bit_cast<std::int64_t>(get(8))};
    b.initial_margin_ppm = static_cast<std::uint32_t>(get(4));
    b.maintenance_margin_ppm = static_cast<std::uint32_t>(get(4));
    b.capital_stress_ppm = static_cast<std::uint32_t>(get(4));
    const auto result = encode(b);
    if (!result || !std::equal(bytes.begin(), bytes.end(), result.value.begin()))
        return {};
    return {b, Status::ok};
}
Assessment assess(const Budget& b, const Account& a, const Observation& o, const Inputs& x,
                  Time now) noexcept {
    Assessment out{};
    const auto fail = [&](Status s) {
        out.status = s;
        return out;
    };
    const auto limits = static_limits(b);
    if (!limits)
        return fail(limits.status);
    if (o.stamp.identity != b.identity || x.basis.identity != b.identity ||
        x.risk_horizon != b.risk_horizon || x.liquidation_horizon != b.liquidation_horizon)
        return fail(Status::incompatible);
    if (o.stamp.quality != Quality::valid || x.basis.quality != Quality::valid)
        return fail(Status::unavailable);
    if (!o.stamp.sequence || !x.basis.sequence || x.basis.sequence > o.stamp.sequence ||
        x.basis.available.value > o.stamp.available.value ||
        x.available.value < x.basis.available.value || x.valid_until.value < x.available.value ||
        !x.source || !x.version || x.origin > Origin::causal_estimate || o.bid.value <= 0 ||
        o.ask.value < o.bid.value || o.bid_size.value < 0 || o.ask_size.value < 0 ||
        x.sigma_h.value <= 0 || x.stress_move.value < 0 || x.liquidation_cost.value < 0 ||
        x.market_volume.value < 0)
        return fail(Status::invalid);
    if (o.stamp.available.value > now.value || x.available.value > now.value)
        return fail(Status::future);
    if (now.value > x.valid_until.value || now.value - x.available.value > b.input_ttl.value ||
        now.value - o.stamp.available.value > b.input_ttl.value ||
        now.value - x.basis.available.value > b.input_ttl.value)
        return fail(Status::stale);
    std::int64_t stress_unit{};
    if (!checked_add(x.stress_move.value, x.liquidation_cost.value, stress_unit))
        return fail(Status::overflow);
    if (!stress_unit)
        return fail(Status::invalid);
    out.capital_state = evaluate_capital(a, o.bid, o.ask, limits.value.capital);
    if (out.capital_state.status != Status::ok)
        return fail(out.capital_state.status);
    out.capital_basis = out.capital_state.minimum_equity;
    if (out.capital_basis.value <= 0) {
        out.breached = Constraint::capital;
        return fail(Status::infeasible);
    }
    using ledger_detail::SignedWide;
    const auto cap = [](SignedWide v) {
        return Quantity{static_cast<std::int64_t>(
            std::min(v, SignedWide{std::numeric_limits<std::int64_t>::max()}))};
    };
    out.caps = {
        b.max_position,
        cap(b.max_notional.value / o.ask.value),
        cap(static_cast<SignedWide>(out.capital_basis.value) * b.leverage_ppm / ppm / o.ask.value),
        cap(static_cast<SignedWide>(out.capital_basis.value) * b.concentration_ppm / ppm /
            o.ask.value),
        cap(b.risk_money.value / x.sigma_h.value),
        cap(b.stress_loss.value / stress_unit),
        cap(static_cast<SignedWide>(x.market_volume.value) * b.volume_participation_ppm / ppm)};
    auto upper = b.max_position.value;
    for (auto q : out.caps)
        upper = std::min(upper, q.value);
    out.upper = {upper};
    out.lower = {-std::min(upper, b.max_short.value)};
    out.liquidation_capacity = out.caps[6];
    out.child_limit = {std::min(b.max_child.value, out.liquidation_capacity.value)};
    for (unsigned i = 0; i < out.caps.size(); ++i) {
        if (out.caps[i].value == out.upper.value)
            out.long_active |= 1U << i;
        if (out.caps[i].value == -out.lower.value)
            out.short_active |= 1U << i;
    }
    if (-out.lower.value == b.max_short.value)
        out.short_active |= Constraint::borrow;
    if (!checked_sub(a.position.value, a.pending_sell.value, out.committed_lower.value) ||
        !checked_add(a.position.value, a.pending_buy.value, out.committed_upper.value))
        return fail(Status::overflow);
    const auto worst = std::max(-static_cast<SignedWide>(out.committed_lower.value),
                                static_cast<SignedWide>(out.committed_upper.value));
    if (!ledger_detail::narrow(worst, out.worst_absolute.value) ||
        !checked_mul(out.worst_absolute.value, x.sigma_h.value, out.risk_used.value) ||
        !checked_mul(out.worst_absolute.value, stress_unit, out.stress_used.value) ||
        !checked_mul(out.worst_absolute.value, o.ask.value, out.notional_used.value))
        return fail(Status::overflow);
    for (unsigned i = 0; i < out.caps.size(); ++i)
        if (out.worst_absolute.value > out.caps[i].value)
            out.breached |= 1U << i;
    if (-static_cast<SignedWide>(out.committed_lower.value) > b.max_short.value)
        out.breached |= Constraint::borrow;
    if (out.capital_state.breached || out.capital_state.initial_gap.value > 0)
        out.breached |= Constraint::capital;
    out.status = Status::ok;
    return out;
}
} // namespace research::risk_budget
