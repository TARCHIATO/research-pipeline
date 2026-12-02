#pragma once
#include "research/capital.hpp"
#include "research/strategy.hpp"
#include <array>
#include <cstddef>
#include <span>
namespace research::risk_budget {
inline constexpr std::uint32_t schema = 1, ppm = 1'000'000;
inline constexpr std::size_t image_size = 156;
// Hard limits only. Optimizer preferences (gamma, ambiguity) remain in C01.
struct Budget final {
    std::uint64_t id{1}, version{1};
    Identity identity{1, 1, 1};
    Duration risk_horizon{1'000'000'000}, liquidation_horizon{5'000'000'000},
        input_ttl{250'000'000};
    Money risk_money{100 * money_scale}, stress_loss{500 * money_scale},
        max_notional{10'000 * money_scale};
    std::uint32_t leverage_ppm{ppm}, concentration_ppm{ppm}, top_participation_ppm{100'000},
        volume_participation_ppm{100'000};
    Quantity max_position{50}, max_short{50}, max_child{10};
    Money max_cash_debt{};
    std::uint32_t initial_margin_ppm{ppm}, maintenance_margin_ppm{ppm}, capital_stress_ppm{10'000};
    constexpr bool operator==(const Budget&) const noexcept = default;
};
struct StaticLimits final {
    RiskConfig risk{};
    CapitalConfig capital{};
    TrackingConfig tracking{};
};
enum class Origin : std::uint8_t { declared_scenario, causal_estimate };
// Monetary moves per asset, already expressed over the named horizons.
// No annualization, square-root-time extrapolation or volume estimator here.
struct Inputs final {
    Stamp basis{};
    Time available{}, valid_until{};
    Duration risk_horizon{}, liquidation_horizon{};
    Price sigma_h{}, stress_move{}, liquidation_cost{};
    Quantity market_volume{}; // aggregate market volume over liquidation_horizon
    std::uint64_t source{}, version{};
    Origin origin{Origin::declared_scenario};
    constexpr bool operator==(const Inputs&) const noexcept = default;
};
enum Constraint : std::uint32_t {
    position = 1U,
    notional = 2U,
    leverage = 4U,
    concentration = 8U,
    volatility = 16U,
    stress = 32U,
    liquidity = 64U,
    borrow = 128U,
    capital = 256U
};
struct Assessment final {
    Status status{Status::invalid};
    Quantity lower{}, upper{}, committed_lower{}, committed_upper{}, worst_absolute{},
        liquidation_capacity{}, child_limit{};
    Money capital_basis{}, risk_used{}, stress_used{}, notional_used{};
    // Position, notional, leverage, concentration, monetary risk, stress,
    // liquidity.
    std::array<Quantity, 7> caps{};
    std::uint32_t long_active{}, short_active{}, breached{};
    CapitalState capital_state{};
};
[[nodiscard]] Status validate(const Budget&) noexcept;
[[nodiscard]] Result<StaticLimits> static_limits(const Budget&) noexcept;
[[nodiscard]] Result<std::array<std::byte, image_size>> encode(const Budget&) noexcept;
[[nodiscard]] Result<Budget> decode(std::span<const std::byte>) noexcept;
// Diagnostic only: no ledger mutation, order authorization or runtime
// attachment.
[[nodiscard]] Assessment assess(const Budget&, const Account&, const Observation&, const Inputs&,
                                Time) noexcept;
static_assert(std::is_trivially_copyable_v<Budget>);
static_assert(std::is_trivially_copyable_v<Assessment>);
} // namespace research::risk_budget
