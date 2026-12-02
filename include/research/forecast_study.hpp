#pragma once
#include "research/forecast_model.hpp"
#include <filesystem>
#include <vector>

namespace research::study {
enum class Family : std::uint8_t { null_price, persistent_signal };
enum class Cohort : std::uint8_t { train, validation, heldout };
inline constexpr std::array<std::uint64_t, 4> train_seeds{41217, 41218, 41219, 41220};
inline constexpr std::array<std::uint64_t, 2> validation_seeds{45569, 45570};
inline constexpr std::array<Duration, 2> horizons{{{500'000}, {1'000'000}}};
struct Trajectory final {
    std::vector<Observation> quotes;
    std::vector<data::LabelRequest> requests;
    std::vector<data::LabelRow> rows;
};
[[nodiscard]] learning::TrainingConfig configuration(Duration horizon) noexcept;
[[nodiscard]] Trajectory generate(Family, std::uint64_t seed, Cohort, std::size_t slot,
                                  std::size_t points, Duration horizon);
[[nodiscard]] double oracle_mean(const data::LabelRow&, Family) noexcept;
// Three offline stages. prepare commits seeds and design. fit reads only
// train/validation, freezes model hashes. evaluate opens heldout once.
void prepare(const std::filesystem::path&, std::size_t points = 4096);
void freeze(const std::filesystem::path&);
void evaluate(const std::filesystem::path&);
} // namespace research::study
