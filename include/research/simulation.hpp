#pragma once
#include "research/accounting.hpp"
#include "research/closeout.hpp"
#include "research/cost_policy.hpp"
#include "research/epoch.hpp"
#include "research/fallback.hpp"
#include "research/native_control.hpp"
#include "research/parent.hpp"
#include "research/published_forecast.hpp"
#include "research/risk_runtime.hpp"
#include <cstddef>
#include <cstdint>
namespace research {
enum class Scenario : std::uint8_t { no_alpha, trend, reversal, gap };
struct SimulationConfig final {
    std::uint64_t seed{7};
    Scenario scenario{Scenario::no_alpha};
    Duration cadence{100'000'000};
};
class SyntheticMarket final {
    SimulationConfig config_{};
    std::uint64_t rng_{}, sequence_{};
    std::int64_t mid_{100 * money_scale};
    [[nodiscard]] std::uint64_t random() noexcept;

  public:
    explicit SyntheticMarket(SimulationConfig config) noexcept
        : config_(config), rng_(config.seed ? config.seed : UINT64_C(0x9e3779b97f4a7c15)) {}
    [[nodiscard]] Result<Observation> next() noexcept;
};
struct PipelineConfig final {
    Identity identity{1, 1, 1};
    Money initial_cash{100'000 * money_scale};
    SupervisorConfig supervision{};
    ForecastConfig forecast{};
    TargetConfig target{};
    RiskConfig risk{};
    TrackingConfig tracking{};
    Duration order_latency{100'000'000};
    Money fee_per_asset{1000};
    Money drawdown_limit{5'000 * money_scale};
    AccountingConfig accounting{};
    CapitalConfig capital{};
    NativeControlConfig native_control{};
    ParentConfig parent{};
    std::uint64_t epoch_source{};
    Quantity quantity_step{1};
    FallbackConfig fallback{};
    PublishedForecastConfig published_forecast{};
    CostRuntimeConfig cost_runtime{};
    DecisionPolicy decision_policy{};
    RiskRuntimeConfig risk_control{};
    bool cost_updates{};       // opt-in; durable SessionEngine/source runtime only
    CloseoutConfig closeout{}; // Optional immutable end-of-session schedule.
};
struct Step final {
    Observation observation{};
    Decision decision{};
    TargetPublication target_policy{};
    CostDecision cost_policy{};
    OrderRequest submitted{};
    Fill fill{};
    std::uint64_t canceled_order_id{};
    Account account{};
    Money equity{};
    double cost_per_asset{}; // max(configured floor, observed half-spread + fee)
    Permission permission{};
    Status status{Status::ok};
    std::uint64_t digest{};
};
class Pipeline final {
    PipelineConfig config_{};
    Ledger<> ledger_;
    Supervisor supervisor_;
    DrawdownBudget drawdown_{};
    OrderRequest pending_{};
    Time fill_due_{};
    std::uint64_t decision_id_{}, order_id_{}, fill_id_{};
    std::uint64_t digest_{UINT64_C(14695981039346656037)};
    Time now_{};
    Status terminal_fault_{Status::ok};
    void hash(std::uint64_t) noexcept;
    void hash_step(const Step&) noexcept;

  public:
    explicit Pipeline(PipelineConfig) noexcept;
    [[nodiscard]] Step on_observation(const Observation&) noexcept;
    [[nodiscard]] Permission on_timer(Time now) noexcept {
        auto p = supervisor_.check(now);
        if (config_.cost_runtime.enabled &&
            cost_runtime_status(config_.cost_runtime, now) != Status::ok)
            return {OperationalState::suspended, cost_runtime_status(config_.cost_runtime, now),
                    false, false};
        return p;
    }
    [[nodiscard]] const Account& account() const noexcept {
        return ledger_.account();
    }
    [[nodiscard]] std::uint64_t digest() const noexcept {
        return digest_;
    }
    [[nodiscard]] Status terminal_fault() const noexcept {
        return terminal_fault_;
    }
};
} // namespace research
