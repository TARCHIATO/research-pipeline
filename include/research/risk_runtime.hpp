#pragma once
#include "research/risk_execution.hpp"
#include "research/risk_liquidation.hpp"
namespace research {
struct PipelineConfig;
enum class RiskHistoryPolicy : std::uint8_t { session_retention, rolling_window };
struct RiskRuntimeConfig final {
    bool enabled{};
    std::uint64_t source{};
    risk_budget::Budget budget{};
    risk_liquidation::Config pacing{};
    RiskHistoryPolicy history{RiskHistoryPolicy::session_retention};
};
struct RiskUpdate final {
    std::uint64_t source{}, expected_version{}, version{};
    risk_budget::Inputs inputs{};
    std::array<std::uint8_t, 32> provenance{};
    constexpr bool operator==(const RiskUpdate&) const noexcept = default;
};
[[nodiscard]] bool valid_risk_runtime(const PipelineConfig&) noexcept;
} // namespace research
