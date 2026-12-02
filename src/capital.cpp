#include "research/capital.hpp"
#include <algorithm>
namespace research {
Result<Account> reserve_proposal(const Account& original, Side side, Quantity q, Price price,
                                 Money fee) noexcept {
    if (q.value < 0 || price.value <= 0 || fee.value < 0 ||
        (side != Side::buy && side != Side::sell))
        return {};
    auto a = original;
    auto& pending = side == Side::buy ? a.pending_buy : a.pending_sell;
    auto& cash = side == Side::buy ? a.pending_buy_cash : a.pending_sell_cash;
    auto& fees = side == Side::buy ? a.pending_buy_fees : a.pending_sell_fees;
    std::int64_t n{}, f{};
    if (!checked_mul(price.value, q.value, n) || !checked_mul(fee.value, q.value, f) ||
        !checked_add(pending.value, q.value, pending.value) ||
        !checked_add(cash.value, n, cash.value) || !checked_add(fees.value, f, fees.value))
        return {{}, Status::overflow};
    update_reserve_bounds(a, side, q.value, price, fee);
    return {a, Status::ok};
}
CapitalState evaluate_capital(const Account& a, Price bid, Price ask,
                              const CapitalConfig& config) noexcept {
    CapitalState out{};
    out.enabled = config.enabled;
    if (!config.enabled)
        return out;
    const auto fail = [&](Status status) {
        out.status = status;
        out.breached = true;
        out.reason =
            status == Status::unavailable ? CapitalReason::unavailable : CapitalReason::numeric;
        return out;
    };
    if (!valid_capital_config(config) || bid.value <= 0 || ask.value < bid.value ||
        a.pending_buy.value < 0 || a.pending_sell.value < 0 || a.pending_buy_cash.value < 0 ||
        a.pending_sell_cash.value < 0 || a.pending_buy_fees.value < 0 ||
        a.pending_sell_fees.value < 0 || a.buy_fee_ceiling.value < 0 ||
        a.sell_fee_ceiling.value < 0 || a.buy_price_ceiling.value < 0 ||
        a.sell_price_floor.value < 0)
        return fail(Status::invalid);
    if ((a.pending_buy.value > 0 && a.pending_buy_cash.value == 0) ||
        (a.pending_sell.value > 0 && a.pending_sell_cash.value == 0))
        return fail(Status::unavailable);
    const auto buy_price = stressed_price(ask, config.price_stress_ppm, Side::buy);
    const auto sell_price = stressed_price(bid, config.price_stress_ppm, Side::sell);
    if (!buy_price || !sell_price)
        return fail(!buy_price ? buy_price.status : sell_price.status);
    if ((a.pending_buy.value > 0 && a.buy_price_ceiling.value <= 0) ||
        (a.pending_sell.value > 0 && a.sell_price_floor.value <= 0))
        return fail(Status::unavailable);
    const auto buy_bound = std::max(a.buy_price_ceiling.value, buy_price.value.value);
    const auto sell_bound = a.sell_price_floor.value > 0
                                ? std::min(a.sell_price_floor.value, sell_price.value.value)
                                : sell_price.value.value;
    if (!checked_mul(buy_bound, a.pending_buy.value, out.buy_cash_bound.value) ||
        !checked_mul(sell_bound, a.pending_sell.value, out.sell_cash_bound.value) ||
        !checked_mul(a.buy_fee_ceiling.value, a.pending_buy.value, out.buy_fee_bound.value) ||
        !checked_mul(a.sell_fee_ceiling.value, a.pending_sell.value, out.sell_fee_bound.value))
        return fail(Status::overflow);
    if (out.buy_cash_bound.value < a.pending_buy_cash.value ||
        out.sell_cash_bound.value > a.pending_sell_cash.value ||
        out.buy_fee_bound.value < a.pending_buy_fees.value ||
        out.sell_fee_bound.value < a.pending_sell_fees.value)
        return fail(Status::invalid);
    using ledger_detail::SignedWide;
    for (unsigned corner = 0; corner < 4; ++corner) {
        const bool buy = (corner & 1U) != 0, sell = (corner & 2U) != 0;
        const SignedWide q = static_cast<SignedWide>(a.position.value) +
                             (buy ? a.pending_buy.value : 0) - (sell ? a.pending_sell.value : 0);
        const SignedWide cash =
            static_cast<SignedWide>(a.cash.value) - (buy ? out.buy_cash_bound.value : 0) +
            (sell ? out.sell_cash_bound.value : 0) - (buy ? out.buy_fee_bound.value : 0) -
            (sell ? out.sell_fee_bound.value : 0);
        std::int64_t q64{}, cash64{};
        if (!ledger_detail::narrow(q, q64) || !ledger_detail::narrow(cash, cash64))
            return fail(Status::overflow);
        const SignedWide absq =
            q64 < 0 ? -static_cast<SignedWide>(q64) : static_cast<SignedWide>(q64);
        std::int64_t gross{}, equity{}, cash_gap{}, short_gap{}, initial{}, maintenance{};
        if (!ledger_detail::narrow(absq * ask.value, gross) ||
            !ledger_detail::narrow(cash + q * (q >= 0 ? bid.value : ask.value), equity) ||
            !ledger_detail::narrow(std::max(SignedWide{0}, -cash - config.max_cash_debt.value),
                                   cash_gap) ||
            !ledger_detail::narrow(std::max(SignedWide{0}, -q - config.max_short.value), short_gap))
            return fail(Status::overflow);
        const SignedWide initial_required =
            (static_cast<SignedWide>(gross) * config.initial_margin_ppm + 999'999) / 1'000'000;
        const SignedWide maintenance_required =
            (static_cast<SignedWide>(gross) * config.maintenance_margin_ppm + 999'999) / 1'000'000;
        if (!ledger_detail::narrow(std::max(SignedWide{0}, initial_required - equity), initial) ||
            !ledger_detail::narrow(std::max(SignedWide{0}, maintenance_required - equity),
                                   maintenance))
            return fail(Status::overflow);
        out.cash_gap.value = std::max(out.cash_gap.value, cash_gap);
        out.short_gap.value = std::max(out.short_gap.value, short_gap);
        out.initial_gap.value = std::max(out.initial_gap.value, initial);
        out.maintenance_gap.value = std::max(out.maintenance_gap.value, maintenance);
        if (corner == 0 || equity < out.minimum_equity.value)
            out.minimum_equity = {equity};
    }
    out.breached =
        out.cash_gap.value > 0 || out.short_gap.value > 0 || out.maintenance_gap.value > 0;
    if (out.cash_gap.value > 0)
        out.reason = CapitalReason::cash_debt;
    else if (out.short_gap.value > 0)
        out.reason = CapitalReason::stock_borrow;
    else if (out.maintenance_gap.value > 0)
        out.reason = CapitalReason::maintenance_margin;
    else if (out.initial_gap.value > 0)
        out.reason = CapitalReason::initial_margin;
    return out;
}
bool admissible_capital(const CapitalState& before, const CapitalState& after,
                        bool reducing) noexcept {
    if (before.status != Status::ok || after.status != Status::ok)
        return false;
    if (!after.enabled)
        return true;
    if (after.cash_gap.value == 0 && after.short_gap.value == 0 && after.initial_gap.value == 0)
        return true;
    return reducing && after.cash_gap.value <= before.cash_gap.value &&
           after.short_gap.value <= before.short_gap.value &&
           after.initial_gap.value <= before.initial_gap.value &&
           after.maintenance_gap.value <= before.maintenance_gap.value;
}
} // namespace research
