#include "research/native_features.hpp"
#include "research/native_protocol.hpp"
#include "research/target_math_contract.hpp"
#include <locale>
#include <sstream>
namespace research::native_protocol {
const std::array<Candidate, candidate_count>& candidates() noexcept {
    static const std::array<Candidate, candidate_count> c = [] {
        std::array<Candidate, candidate_count> a{};
        for (std::uint32_t n = 0; n < 3; ++n)
            a[n] = {n + 1, Policy::simple, {static_cast<std::int64_t>(2U << n)}, 0, false};
        constexpr std::array<std::uint32_t, 3> ridge{1000000, 10000000, 100000000};
        for (std::uint32_t n = 0; n < 9; ++n)
            a[n + 3] = {n + 4,
                        Policy::learned,
                        {static_cast<std::int64_t>(2U << (n % 3))},
                        ridge[n / 3],
                        true};
        a[12] = {13, Policy::cash, {}, 0, false};
        return a;
    }();
    return c;
}
std::uint32_t mask(Cohort c) noexcept {
    return c == Cohort::train        ? 7U
           : c == Cohort::validation ? 47U
           : c == Cohort::reserved   ? 255U
                                     : 0U;
}
std::uint32_t per_family(Cohort c) noexcept {
    return c == Cohort::train        ? 4U
           : c == Cohort::validation ? 8U
           : c == Cohort::reserved   ? 16U
                                     : 0U;
}
std::uint32_t cases(Cohort c) noexcept {
    std::uint32_t count{};
    for (std::uint32_t n = 0; n < 8; ++n)
        count += (mask(c) >> n) & 1U;
    return count * per_family(c);
}
Result<Time> epoch(Cohort c, std::uint32_t family, std::uint32_t ordinal) noexcept {
    if (family >= 8 || ordinal >= per_family(c) || !(mask(c) & (1U << family)))
        return {{}, Status::invalid};
    const auto base = c == Cohort::train        ? 1000000000ULL
                      : c == Cohort::validation ? 3000000000000ULL
                                                : 9000000000000ULL;
    std::uint64_t index{};
    for (std::uint32_t n = 0; n < family; ++n)
        index += (mask(c) >> n) & 1U;
    index = index * per_family(c) + ordinal;
    return {{base + index * 100000000000ULL}, Status::ok};
}
SourceConfig profile() {
    SourceConfig c{};
    auto& a = c.account;
    a.identity = {1, 1, 1};
    a.initial_cash = {100000 * money_scale};
    a.supervision = {{5000000}, {20000000}};
    a.forecast = {{1000000000}, {20000000}, .1, .0004, .001};
    a.target = {.005, .1, {10}};
    a.order_latency = {100000000};
    a.fee_per_asset = {1000};
    a.drawdown_limit = {500 * money_scale};
    a.accounting = {7, 8, 9};
    a.native_control = {true, 6, {20000000}, {1000000000}};
    a.fallback.reducing_hold = {15000000};
    auto& risk = a.risk_control;
    risk.enabled = true;
    risk.source = 30;
    risk.history = RiskHistoryPolicy::rolling_window;
    auto& b = risk.budget;
    b.identity = a.identity;
    b.risk_horizon = a.forecast.horizon;
    b.liquidation_horizon = {5000000000};
    b.input_ttl = {20000000};
    b.risk_money = {2 * money_scale};
    b.stress_loss = {5 * money_scale};
    b.max_notional = {1000 * money_scale};
    b.max_position = {10};
    b.max_short = {10};
    b.max_child = {4};
    b.top_participation_ppm = 100000;
    b.volume_participation_ppm = 100000;
    const auto limits = risk_budget::static_limits(b);
    if (!limits)
        throw std::invalid_argument("protocol limits");
    a.risk = limits.value.risk;
    a.capital = limits.value.capital;
    a.tracking = limits.value.tracking;
    a.cost_runtime = {true, 901, 1, {0}, {UINT64_MAX}, a.forecast.horizon, {}};
    a.cost_runtime.model.fee_per_asset = a.fee_per_asset;
    constexpr auto session = lob::domain::SessionId::from_text("NATIVG2049");
    static_assert(session.has_value());
    auto& n = c.native;
    n.bridge = {{lob::domain::FeedId{7}, lob::domain::ChannelId{3}, *session,
                 lob::domain::TradingDay{20261119}},
                a.identity,
                0,
                {10000},
                {1},
                false,
                {10000}};
    n.units = {1,
               6,
               a.identity,
               {10000},
               {1},
               256,
               {5896800},
               {10},
               {20000000},
               true,
               dimensional::StressConvention::dimensionless_diagnostic};
    n.macro.tau_min_ms = n.macro.tau_max_ms = 128;
    n.hjb = {.eta_0 = .02,
             .alpha = 0,
             .risk_aversion = .01,
             .time_horizon_seconds = 1,
             .terminal_penalty = .1,
             .rho_min = .1,
             .eta_min = .0001,
             .eta_max = 100,
             .max_state_age_ns = 20000000};
    n.window = {{1000000}, 2, 1e-8};
    n.action_step = {1000000000};
    n.control_source = 6;
    c.service = {true, 12, {{50000000}, {20000000}, {1000}, true}, {5000000}, true};
    c.risk_producer.enabled = true;
    c.risk_producer.provenance =
        provenance::sha256("NATIVEG2RISK001 observed-volume window128 minimum32");
    auto& e = c.risk_producer.estimator;
    e.identity = a.identity;
    e.window = 128;
    e.minimum_returns = 32;
    e.cadence = {1000000};
    e.risk_horizon = b.risk_horizon;
    e.liquidation_horizon = b.liquidation_horizon;
    e.ttl = b.input_ttl;
    e.volume_mode = risk_estimator::VolumeMode::observed_trades;
    e.fee_per_asset = a.fee_per_asset;
    return c;
}
std::string specification() {
    const auto bytes = encode_source_config(profile());
    if (!bytes)
        throw std::invalid_argument("protocol source profile");
    provenance::Sha256 hash;
    if (hash.update({reinterpret_cast<const std::uint8_t*>(bytes.value.bytes.data()),
                     bytes.value.size}) != Status::ok)
        throw std::invalid_argument("profile hash");
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "RPNATIVEDESIGN001\n"
      << "scope directional_fixed_identity_step1_native_M1_M2_M3_M5_C01_C02_source_outbox "
         "no_informed_drift no_market_qualification\n"
      << "feature_contract " << provenance::hex(provenance::sha256(native_features::contract))
      << "\ntarget_contract " << target_reference::math_contract_hash << "\nbase_profile "
      << provenance::hex(hash.finish()) << "\n"
      << "clock local_case_epoch quote_tick_index0 available_plus205 raw_clock_sub999900 "
         "calibration_offset1000000_uncertainty100 source_subns0_1_2_3 "
         "producer_timestamp_canonical0 cadence1000000 warmup65636 score10000 liquidation5000 "
         "slot100000000000 model_available2000000000000 validation_freeze8000000000000 "
         "test_end24000000000000\n"
      << "labels latency100000000 horizon1000000000 ttl20000000 wait0 gap2000000 fee1000 "
         "query_score_only maturity_before_score_end exclude_warmup_liquidation\n"
      << "cohorts train_mask7_count4 validation_mask47_count8 reserved_mask255_count16 "
         "trajectory_unit independent_keys_conditional_on_deterministic_warmup\n"
      << "families null persistent weak decay inverted clustered_volatility adverse_gap "
         "thinning_liquidity\n"
      << "generator_contract native_exogenous_v1 sha256_counter_v1 rejection_modulo "
         "latent_evaluator_only mid_reflect64_ticks gap32_ticks gap_at5000 thin_at5000_7000\n"
      << "generator_rates_permille move20 bias_persistent150 bias_weak50 flip1 cluster_move100 "
         "decay_linear5000 spread_ticks2_stress8 "
         "depth_total1100_bid550_plus_signal300_ask550_minus_signal300 thin_total20_signal6 "
         "volume_normal10_thin0\n"
      << "generator_order each_tick_price_from_previous_latent_then_flip_then_observed_depth; "
         "sha_lanes_flip0_move1_direction2_initial_sign3_volume4_reserved5_6_7; use_all_lanes "
         "branch_independent; direction_up_threshold500_plus_bias_times_previous_sign; "
         "move_gate20_of1000; initial_sign_mod2\n"
      << "generator_details null_bias0 persistent150 weak50 "
         "decay_floor150_times_remaining5000_div5000 inverted_depth_sign_reversed_at5000 "
         "cluster_move100_alternating500tick_blocks gap_minus32_times_previous_latent reflected64 "
         "one_reflection; executions_split_bid_ask then_quote_replace then_publish; "
         "warmup047_triangle_floor_tick_div100_mod5 depth1000_100 executed_volume1\n"
      << "inverted_unseen reverse_signal_after_score_midpoint decay_unseen_not_train "
         "cluster_validation_only gap_liquidity_reserved_only\n"
      << "warmup shared_deterministic_047_pattern flat_no_orders no_fit_no_selection "
         "market_executions1_per_tick clock_shift_only\n"
      << "venue IOC_at_arrival_current_BBO fee1000 no_fill_before_sent_plus_latency "
         "top_stock_and_causal_flow_bucket10pct_bucket_cap10 shared_exogenous_innovations "
         "per_actor_capacity no_self_impact no_queue_claim "
         "liquidation_restores_normal_depth_and_flow\n"
      << "candidates id1_3_simple_limits2_4_8 id4_12_learned_ridge_grid_limits id13_cash "
         "no_oracle_candidate all_same_hard_risk_and_native_service\n"
      << "fit ridge_ppb1000000_10000000_100000000 min_rows512 min_bucket128 max_z8 "
         "variance_floor1e-12 min_support128 versions1_2_3 train_only "
         "three_fits_no_refit_after_validation\n"
      << "selection validation_only "
         "eligible_coverage95pct_no_censor_no_hard_fault_nonzero_reference_exposure_defined_Sharpe_"
         "positive_net_mean exposure_gap_abs_Alearned_minus_Areference_div_Areference_le10pct "
         "baseline_closest_exposure_then_id A_time_integral_abs_position_over_score_time "
         "baseline_zero_ineligible "
         "learned_max_net_mean_subject_MDD_not_above_baseline_then_Sharpe_then_id "
         "no_eligible_stop_before_reserve\n"
      << "heldout one_selected_one_matched_simple_cash no_additional_search_or_threshold_changes\n"
      << "metrics "
         "net_equity_after_all_facts_fees_financing_return_over_equal10s_score_plus5s_liquidation_"
         "endpoint not_annualized sample_sd_n_minus1 Sharpe_undefined_sd_below1e-12 "
         "no_zero_imputation MDD_relative_running_peak_including_liquidation A_exposure_score_only "
         "hard_fault_ledger_unauthorized_order_leak_binding_insolvency "
         "report_all_exogenous_risk_breaches_cost_turnover_financing_excess_area_and_duration\n"
      << "inference paired_stratified_trajectory_percentile_bootstrap4095 "
         "same_indices_for_all_metrics equal_family_weights independent_rng_domain alpha50000ppm "
         "Bonferroni_three_endpoints quantile_ceil_Bp_minus1 "
         "asymptotic_not_finite_sample_guarantee\n"
      << "goal three_one_sided_bounds mean_net_lower_gt0 Sharpe_delta_lower_gt0 "
         "mean_MDD_delta_upper_lt0 p95_and_worst_sample_MDD_nonworse_tol1e-12 "
         "quantile_ceil_Np_minus1 exposure_gap_le10pct coverage_ge95pct no_censor_no_hard_fault "
         "complete_all128 no_posthoc_rescale\n"
      << "G2 technical_reference_review_distinct_from_goal_gain no_automatic_gate_closure "
         "negative_results_preserved all_failures_and_unavailability_reported\n"
      << "budgets train12 validation40 reserved128 fits3 validation_evaluations520 "
         "reserved_evaluations384 bootstrap4095 memory512MiB disk2GiB require_free3GiB "
         "retention_all_source_keys_hashes_summaries "
         "full_WAL_first_reserved_ordinal_each_family_selected_and_reference plus_all_faults "
         "stop_if_budget_exceeded\n"
      << "lifecycle design_freeze_before_any_data "
         "execution_activation_exact_source_generator_evaluator_runtime_conformance_before_train "
         "issue_fsync_before_key failure_consumes_campaign no_retry incomplete_issue_no_reissue "
         "replay_completed_identical_artifact_only reserve_after_train_and_validation_close\n";
    return s.str();
}
} // namespace research::native_protocol
