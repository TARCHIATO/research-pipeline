#include "research/accounting.hpp"
#include <limits>
namespace research {
namespace {
__extension__ typedef unsigned __int128 Wide;
}
Status CashAccrual::add(Money principal, std::uint32_t rate, Duration elapsed) noexcept {
    if (principal.value < 0 || rate > 1'000'000'000 || year_.value == 0 ||
        elapsed.value > year_.value - elapsed_.value)
        return Status::invalid;
    // Split before the time multiplication: the unsplit triple product need
    // not fit 128 bits. No intermediate rounding or double conversion.
    constexpr std::uint64_t scale = 1'000'000'000;
    const Wide annual = static_cast<Wide>(principal.value) * rate;
    const Wide whole = annual / scale, remainder = annual % scale;
    const Wide product = whole * elapsed.value;
    Wide result = static_cast<Wide>(whole_) + product / year_.value;
    const Wide residual = (product % year_.value) * scale + remainder * elapsed.value + remainder_;
    const Wide denominator = static_cast<Wide>(year_.value) * scale;
    result += residual / denominator;
    if (result > static_cast<Wide>(std::numeric_limits<std::int64_t>::max()))
        return Status::overflow;
    whole_ = static_cast<std::int64_t>(result);
    remainder_ = residual % denominator;
    elapsed_.value += elapsed.value;
    return Status::ok;
}
Result<Money> CashAccrual::rounded_total() const noexcept {
    if (year_.value == 0)
        return {};
    const Wide denominator = static_cast<Wide>(year_.value) * 1'000'000'000;
    auto result = whole_;
    if (remainder_ * 2 > denominator || (remainder_ * 2 == denominator && (result & 1) != 0)) {
        if (result == std::numeric_limits<std::int64_t>::max())
            return {{}, Status::overflow};
        ++result;
    }
    return {{result}, Status::ok};
}
Result<Money> accrued_cash_charge(Money principal, std::uint32_t rate, Duration elapsed,
                                  Duration year) noexcept {
    CashAccrual accrual(year);
    const auto s = accrual.add(principal, rate, elapsed);
    if (s != Status::ok)
        return {{}, s};
    return accrual.rounded_total();
}
Result<Price> stressed_price(Price p, std::uint32_t stress, Side side) noexcept {
    if (p.value <= 0 || stress >= 1'000'000 || (side != Side::buy && side != Side::sell))
        return {};
    constexpr std::uint64_t scale = 1'000'000;
    const auto multiplier = side == Side::buy ? scale + stress : scale - stress;
    const Wide product = static_cast<Wide>(p.value) * multiplier;
    const Wide rounded = side == Side::buy ? (product + scale - 1) / scale : product / scale;
    if (rounded == 0)
        return {{}, Status::infeasible};
    if (rounded > static_cast<Wide>(std::numeric_limits<std::int64_t>::max()))
        return {{}, Status::overflow};
    return {{static_cast<std::int64_t>(rounded)}, Status::ok};
}
bool valid_capital_config(const CapitalConfig& c) noexcept {
    return c.max_short.value >= 0 && c.max_short.value <= max_policy_quantity &&
           c.max_cash_debt.value >= 0 && c.initial_margin_ppm <= 10'000'000 &&
           c.maintenance_margin_ppm <= c.initial_margin_ppm && c.price_stress_ppm < 1'000'000;
}
} // namespace research
