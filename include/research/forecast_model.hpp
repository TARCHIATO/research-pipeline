#pragma once
#include "research/dataset.hpp"
#include <string>
#include <string_view>

namespace research::learning {
struct TrainingConfig final {
    data::SplitConfig split{};
    data::LabelConfig labels{};
    Price tick{100};
    Time available{};
    std::uint64_t version{1}, minimum_rows{512}, minimum_bucket{128};
    std::uint32_t instrument{1};
    double ridge{0.001}, variance_floor{1e-12}, maximum_z{8};
};
struct ResidualDistribution final {
    std::uint64_t count{};
    double variance{}, q10{}, q50{}, q90{};
};
struct Model final {
    std::uint32_t schema{1};
    TrainingConfig config{};
    data::Normalizer normalizer{};
    data::FeatureVector coefficients{};
    double intercept{};
    ResidualDistribution global{};
    std::array<ResidualDistribution, 2> by_sign{};
    Status status{Status::unavailable};
};
struct Prediction final {
    Stamp basis{};
    Time available{}, valid_until{};
    Duration latency{}, horizon{};
    std::uint64_t model_version{}, support{};
    double mean{}, variance{}, q10{}, q50{}, q90{};
    bool pooled{};
};
// Offline fitting allocates residual buffers. Validation/test rows are never
// included in moments, coefficients, variance or quantile calibration.
[[nodiscard]] Result<Model> fit(std::span<const data::LabelRow>, const TrainingConfig&);
[[nodiscard]] Result<Model> fit(std::span<const data::LabelRow>, const TrainingConfig&,
                                data::Checkpoint);
// Fixed-size prediction; no allocation, mutation or access to labels.
[[nodiscard]] Result<Prediction> predict(const Model&, const data::FeatureState&, Time) noexcept;
[[nodiscard]] bool valid_model(const Model&) noexcept;
// Strict canonical text, classic locale and round-trip decimal doubles.
// These are offline codecs, not a native struct dump or the account WAL.
[[nodiscard]] std::string encode_model(const Model&);
[[nodiscard]] Result<Model> decode_model(std::string_view);
} // namespace research::learning
