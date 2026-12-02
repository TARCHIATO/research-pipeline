#pragma once
#include "research/native_scenario.hpp"
#include <array>
namespace research::native_edge {
inline constexpr std::string_view contract = R"EDGE071(RPNATIVEEDGE071
scope L2_B03_05_latency_fee_quote_probe no_actor_policy_change_no_private_campaign
calendar quote_time_plus_latency0_100_250ms_horizon1s common_first8750_score_decisions all_labels_strictly_before_score_end no_liquidation_labels fixed1251_ring_per_latency
inputs current_observable_quote_and_preintent_prediction_at_exact_quote_available no_truth_no_future_feature predictions_fixed100ms_model other_latency_is_transport_stress_not_matching_model_target
probe one_unit_sign_mean long_exit_bid_minus_entry_ask short_entry_bid_minus_exit_ask minus_two_fees fees0_.001_.002 no_impact_no_financing_no_guaranteed_fill no_account_PnL_MDD_or_Sharpe
selection ex_ante_absmean_gt_current_full_spread_plus2fee_plus_ambiguity_plus_half_gamma_variance gamma_point1 no_future_gate no_zero_mean_probe
metrics common_available_support mid_bias_MSE_zero_same_support sign_mid_gain_half_spreads_cost_net_win gate_net conditional_denominators_missing_retained compensated_sums_no_iid_or_selection_claim
safety finite_bounded_numeric_exact_clock_contiguous_complete_latching_failure checked_epoch no_hot_allocation
)EDGE071";
inline constexpr std::array<std::uint32_t, 3> latencies{0, 100, 250};
inline constexpr std::array<double, 3> fees{0, .001, .002};
inline constexpr std::uint32_t common = 8750, horizon = 1000;
struct Prediction {
    Time at{};
    double mean{}, variance{}, ambiguity{};
};
struct Cell {
    bool defined{}, probe_defined{}, gate_defined{};
    std::uint64_t supported{}, probes{}, wins{}, gated{}, gated_wins{};
    double bias{}, mse{}, zero_mse{}, signed_mid{}, quoted_cost{}, net{}, gated_net{};
};
struct Metrics {
    Status status{Status::unavailable};
    std::uint64_t quotes{}, requested{}, available{}, common_available{}, excluded{}, mature{};
    std::array<Cell, 9> cells{};
};
class Collector {
    struct Sum {
        double value{}, correction{};
        void add(double) noexcept;
    };
    struct Pending {
        bool active{}, entered{}, known{};
        std::uint32_t tick{};
        std::int64_t entry_bid{}, entry_ask{};
        Prediction prediction{};
        std::array<bool, 3> gate{};
    };
    struct Totals {
        Sum bias, mse, zero, signed_mid, cost, net, gated;
    };
    Time epoch_{};
    Status status_{Status::ok};
    std::uint32_t next_{};
    Metrics counts_{};
    std::array<std::array<Pending, 1251>, 3> pending_{};
    std::array<Totals, 9> totals_{};
    [[nodiscard]] Status mature(unsigned, Pending&, const native_scenario::Quote&) noexcept;

  public:
    explicit Collector(Time) noexcept;
    [[nodiscard]] Status observe(const native_scenario::Quote&,
                                 const Prediction* = nullptr) noexcept;
    [[nodiscard]] Metrics finish() const noexcept;
};
} // namespace research::native_edge
