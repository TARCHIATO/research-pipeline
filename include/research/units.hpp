#pragma once
#include "research/contracts.hpp"
namespace research {
[[nodiscard]] bool checked_add(std::int64_t, std::int64_t, std::int64_t&) noexcept;
[[nodiscard]] bool checked_sub(std::int64_t, std::int64_t, std::int64_t&) noexcept;
[[nodiscard]] bool checked_mul(std::int64_t, std::int64_t, std::int64_t&) noexcept;
[[nodiscard]] Result<Price> from_ticks(Ticks, Price tick_size) noexcept;
[[nodiscard]] Result<Ticks> to_ticks_exact(Price, Price tick_size) noexcept;
[[nodiscard]] Result<Quantity> from_lots(Lots, Quantity lot_size) noexcept;
[[nodiscard]] Result<Lots> to_lots_exact(Quantity, Quantity lot_size) noexcept;
[[nodiscard]] Result<Price> from_currency(double) noexcept;
[[nodiscard]] double currency(Price) noexcept;
[[nodiscard]] double seconds(Duration) noexcept;
[[nodiscard]] Result<double> density_per_price(double density_per_tick,
                                               double tick_currency) noexcept;
[[nodiscard]] Result<double>
absolute_sigma_per_sqrt_second(double spot, double relative_annual_sigma,
                               double trading_seconds_per_year) noexcept;
[[nodiscard]] Result<Money> notional(Price, Quantity) noexcept;
[[nodiscard]] Result<Time> advance(Time, Duration) noexcept;
} // namespace research
