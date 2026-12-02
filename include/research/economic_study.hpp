#pragma once
#include "research/economic.hpp"
#include "research/forecast_study.hpp"
#include <filesystem>
namespace research::economic {
inline constexpr std::array<Duration, 3> latencies{{{100000}, {200000}, {500000}}};
inline constexpr std::array<Money, 3> fees{{{10}, {100}, {300}}};
[[nodiscard]] learning::TrainingConfig training_config(Duration horizon, Duration latency) noexcept;
[[nodiscard]] study::Trajectory trajectory(study::Family, std::uint64_t, study::Cohort, std::size_t,
                                           std::size_t, Duration, Duration);
void prepare(const std::filesystem::path&, std::size_t points,
             const std::filesystem::path& previous_seeds);
void freeze(const std::filesystem::path&);
void evaluate(const std::filesystem::path&);
} // namespace research::economic
