#pragma once
#include "research/contracts.hpp"
namespace research {
struct AccountingConfig final {
    std::uint64_t correction_source{}, cash_source{}, reconciliation_source{};
};
struct CapitalConfig final {
    bool enabled{};
    Quantity max_short{};
    Money max_cash_debt{};
    std::uint32_t initial_margin_ppm{1'000'000}, maintenance_margin_ppm{1'000'000},
        price_stress_ppm{};
    std::uint64_t update_source{};
};
struct FillCorrection final {
    std::uint64_t id{}, fill_id{}, expected_revision{}, source_id{};
    Identity identity{};
    Quantity quantity{}; // zero is a complete bust; price and fees must then be zero
    Price price{};
    Money fees{};
    Time available{};
    constexpr bool operator==(const FillCorrection&) const noexcept = default;
};
enum class CashKind : std::uint8_t {
    debit_interest,
    credit_interest,
    stock_borrow,
    financing_adjustment
};
struct CashPosting final {
    std::uint64_t id{}, source_id{}, reference_id{};
    Identity identity{};
    CashKind kind{CashKind::debit_interest};
    Money amount{}; // >=0 except adjustment, where positive is an additional expense
    Time period_begin{}, period_end{}, available{};
    constexpr bool operator==(const CashPosting&) const noexcept = default;
};
struct OrderClosure final {
    std::uint64_t id{}, source_id{}, order_id{};
    Identity identity{};
    Quantity expected_filled{};
    Time through_exchange{}, available{};
    constexpr bool operator==(const OrderClosure&) const noexcept = default;
};
struct AccountReconciliation final {
    std::uint64_t id{}, source_id{};
    Identity identity{};
    Money cash{}, fees{}, financing{};
    Quantity position{};
    std::uint64_t fill_count{}, correction_count{}, cash_posting_count{};
    std::uint64_t borrow_revision{};
    Time through_exchange{}, available{};
    constexpr bool operator==(const AccountReconciliation&) const noexcept = default;
};
struct BorrowUpdate final {
    std::uint64_t id{}, source_id{}, expected_revision{};
    Identity identity{};
    Quantity max_short{};
    Time available{};
    constexpr bool operator==(const BorrowUpdate&) const noexcept = default;
};
namespace accounting_detail {
__extension__ typedef unsigned __int128 UnsignedWide;
}
class CashAccrual final {
    Duration year_{}, elapsed_{};
    std::int64_t whole_{};
    accounting_detail::UnsignedWide remainder_{};

  public:
    explicit CashAccrual(Duration year) noexcept : year_(year) {}
    [[nodiscard]] Status add(Money principal, std::uint32_t annual_rate_ppb,
                             Duration elapsed) noexcept;
    [[nodiscard]] Result<Money> rounded_total() const noexcept;
    [[nodiscard]] Duration elapsed() const noexcept {
        return elapsed_;
    }
};
[[nodiscard]] Result<Money> accrued_cash_charge(Money principal, std::uint32_t annual_rate_ppb,
                                                Duration elapsed, Duration year) noexcept;
[[nodiscard]] Result<Price> stressed_price(Price, std::uint32_t stress_ppm, Side) noexcept;
[[nodiscard]] bool valid_capital_config(const CapitalConfig&) noexcept;
} // namespace research
