#pragma once
#include "research/forecast_model.hpp"
namespace research::odd_forecast {
inline constexpr std::string_view contract = R"ODD072(RPODDFORECAST072
scope L2_B03_03_B03_05_distinct_candidate no_baseline_replacement_no_private_campaign
mean odd_under_imbalance_and_event_OFI_sign_reflection intercept0_even_spread_depth_coefficients0 no_arbitrary_sign_flip
fit train_membership_only_original_label_config_guards physical_counts_unchanged odd_normalization_origin0_RMS original_ridge_two_dimensional_Cholesky real_residuals_recalibrated_global_and_observed_imbalance_sign_no_virtual_replication
runtime same4_causal_features_original_clock_instrument_tick_support_and_max_z_guards residual_quantiles_not_assumed_antisymmetric no_hot_allocation
codec RPODDFORECAST072_enclosing_canonical_RPFORECAST001 explicit_structural_checks not_a_native_Fitted063_envelope no_private_import_promotion
)ODD072";
/** Fit train-admitted physical labels with odd-coordinate RMS scaling and two-dimensional ridge; no virtual sign replication. */
[[nodiscard]] Result<learning::Model> fit(std::span<const data::LabelRow>,
                                          const learning::TrainingConfig&, data::Checkpoint = {});
/** Check the structural restrictions of the odd-mean model contract. */
[[nodiscard]] bool valid(const learning::Model&) noexcept;
/** Evaluate a causal feature state subject to model availability, support and expiry guards. */
[[nodiscard]] Result<learning::Prediction> predict(const learning::Model&,
                                                   const data::FeatureState&, Time) noexcept;
/** Serialize the distinct odd-model envelope in canonical form. */
[[nodiscard]] std::string encode(const learning::Model&);
/** Parse and validate an odd-model envelope without promoting it to a native fit artifact. */
[[nodiscard]] Result<learning::Model> decode(std::string_view);
} // namespace research::odd_forecast
