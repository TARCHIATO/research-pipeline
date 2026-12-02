#pragma once
#include "research/native_scenario.hpp"
#include <array>
namespace research::native_calibration {
inline constexpr std::string_view contract = R"CAL69(RPNATIVECALIBRATION069
scope L2_B03_05_C01_05_public_diagnostic_before_E01_06_campaign no_tuning_selection_bootstrap_or_private_root
inputs observable050_quotes_only eligible_forecast_snapshot_after_actor_step no_truth_or_future_quote_in_prediction immutable_imported_genuine063_fit_bound_to068receipt no_refit
calendar fixed1ms_cadence_latency100ms_horizon1s_score10000 strict_score_cutoff8900_mature1100_unmature predictions_captured_before_entry_and_exit no_cross_case_labels fixed1101_ring
label mid_change_between_first_quote_at_decision_plus100ms_and_plus1100ms tick10000_currency_scale1000000 no_future_backfill no_quote_gap_support_imputation
metrics mature_all_zero_MSE and_same_supported_subset_zero_MSE mean_prediction_minus_realized MSE residual_second_moment_average pinball10_50_90 interval80coverage unsupported_retained no_iid_or_significance_claim_for_overlapping_labels
safety exact_quote_clock_segment_order no_duplicate_gap_or_partial_success invalid_numeric_prediction_latches_failure finite_checked_compensated_sums fixed_memory_no_hot_allocation no_policy_cost_or_risk_math_change
)CAL69";
struct Prediction final {
    double mean{}, variance{}, q10{}, q50{}, q90{};
};
struct Metrics final {
    Status status{Status::unavailable};
    bool defined{};
    std::uint64_t quotes{}, requested{}, available{}, mature{}, supported{}, unmature{}, inside80{};
    double zero_mse_all{}, zero_mse_supported{}, bias{}, mse{}, variance{}, pinball10{},
        pinball50{}, pinball90{};
};
class Collector final {
    struct Sum {
        double value{}, correction{};
        void add(double x) noexcept;
    };
    struct Pending {
        std::uint32_t tick{};
        bool active{}, entered{}, supported{};
        std::int64_t entry_mid2{};
        Prediction prediction{};
    };
    Time epoch_;
    Status status_{Status::ok};
    std::uint32_t next_{};
    Metrics counts_{};
    std::array<Pending, 1101> pending_{};
    Sum all_zero_, supported_zero_, bias_, mse_, variance_, q10_, q50_, q90_;

  public:
    explicit Collector(Time epoch) noexcept;
    [[nodiscard]] Status observe(const native_scenario::Quote&,
                                 const Prediction* = nullptr) noexcept;
    [[nodiscard]] Metrics finish() const noexcept;
};
} // namespace research::native_calibration
