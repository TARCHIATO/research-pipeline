#pragma once
#include "research/ledger.hpp"
namespace research {
enum class CapitalReason : std::uint8_t {
    none,
    unavailable,
    cash_debt,
    stock_borrow,
    maintenance_margin,
    initial_margin,
    numeric
};
struct CapitalState final {
    bool enabled{}, breached{};
    Status status{Status::ok};
    CapitalReason reason{CapitalReason::none};
    Money cash_gap{}, initial_gap{}, maintenance_gap{}, minimum_equity{};
    Quantity short_gap{};
    Money buy_cash_bound{}, sell_cash_bound{}, buy_fee_bound{}, sell_fee_bound{};
};
[[nodiscard]] CapitalState evaluate_capital(const Account&, Price bid, Price ask,
                                            const CapitalConfig&) noexcept;
[[nodiscard]] bool admissible_capital(const CapitalState& before, const CapitalState& after,
                                      bool reducing) noexcept;
[[nodiscard]] Result<Account> reserve_proposal(const Account&, Side, Quantity, Price,
                                               Money) noexcept;
} // namespace research
