#pragma once
#include "research/native_actor.hpp"
#include <array>
#include <span>
namespace research::native_evaluator {
inline constexpr std::string_view contract = R"EVAL(RPNATIVEEVALUATOR001
scope observational_directional_single_instrument_actor053_model054_closeout055_financing056 public_conformance_no_fit_no_selection_no_reserved_keys no_bootstrap_no_actor_WAL G2_open
binding immutable_config69_identity_score_begin_score_end_requested_end_fee_quote_age_expected_quotes_endpoint before_boot separate_actor_policy_source_finance_evaluation_hashes required_new_E01_05_including050_057_and_evaluator
events before_and_after_every_account_event contiguous_pair_same_time_sequence accepted_quote_only no_observer_reentry no_mutation_of_guards_or_orders producer_ack_after_accepted_cash_before_after_snapshot no_financing_double_count
valuation posted_cash_plus_position_at_bid_long_ask_short less_abs_position_times_exit_fee less_unposted_debit_minus_credit_plus_borrow checked_integer_micro_money no_pending_fill_or_trade_fee_reapplication
mark current_accepted_BBO_fresh_inclusive_max_age quote_missing_or_stale_not_zero_imputed MDD_event_sampled_pre_and_post_not_unobserved_continuous_extrema touch_mark_not_guaranteed_executable_full_depth
calendar score_begin_inclusive_score_end_exclusive score_and_total_left_held_inventory_and_committed_and_ask_notional_integrals unsigned128_halves_checked no_future_state_backfill funding_revalued_at_each_callback
availability quote_fresh_time_exact_held_BBO core_permission_time_assessed_until_next_future_dependency_boundary_then_unknown not_outbox_or_venue_sendability capital_and_exported_risk_breach_time_same_assessment_bound
endpoint scheduled_only_after_all_native_quotes_healthy explicit_source_clocked_timer_at_fixed_end drain_no_fill_at_or_after_end bounded_fresh_last_quote_mark_and_finance_to_end observed_mode_preserves056_finish_and_reports_short_coverage
eligibility finished_fault_free_uncensored_flat_no_pending_no_unposted_full_quote_coverage_exact_begin_end_all_expected_quotes_positive_initial_and_marked_equity evaluator_ok no_terminal_fake_flatten
return final_minus_initial_over_initial not_annualized defined_flag_no_censored_zero_imputation MDD_max_peak_minus_equity_over_positive_peak_include_liquidation fees_and_financing_already_in_cash
statistics at_most384_distinct_caller_case_ids Welford_sample_SD_n_minus1 Sharpe_mean_over_SD_only_all_cases_eligible_n_ge2_sd_gt1e_minus12 no_sqrt_time no_independence_or_inference_claim no_policy_pooling_of_public_cases
failure local_latched_evaluator_error_does_not_change_actor partial_actor_fault_or_residual_or_missing_tail_censored_and_return_undefined diagnostics_retained idempotent_finish disabled_hook_preserves056_artifacts
performance fixed_storage_no_hot_cpp_allocations observe_and_snapshot_only_after_configuring no_runtime_path_or_reload no_campaign_activation
)EVAL";
enum class Endpoint : std::uint8_t { observed, scheduled };
struct Config final {
    Identity identity{};
    Time begin{}, score_end{}, end{};
    Money exit_fee{};
    Duration quote_age{};
    std::uint32_t expected_quotes{};
    Endpoint endpoint{Endpoint::scheduled};
    constexpr bool operator==(const Config&) const noexcept = default;
};
[[nodiscard]] bool valid(Config) noexcept;
struct Bytes final {
    std::array<std::byte, 69> bytes{};
    constexpr bool operator==(const Bytes&) const noexcept = default;
};
[[nodiscard]] Result<Bytes> encode(Config) noexcept;
[[nodiscard]] Result<Config> decode(std::span<const std::byte>) noexcept;
struct Area final {
    std::uint64_t lo{}, hi{};
    constexpr bool operator==(const Area&) const noexcept = default;
};
struct Sample final {
    bool before{}, quote_known{}, observation_accepted{}, increase{}, reduce{}, capital_breached{},
        risk_breached{}, hard_fault{};
    Time at{}, assessment_end{};
    std::uint64_t event_sequence{}, account_sequence{}, digest{};
    EventKind kind{EventKind::timer};
    Status event_status{Status::ok};
    Account account{};
    Observation quote{};
    native_financing::State funding{};
};
[[nodiscard]] Sample capture(bool before, const Event&, const SessionEngine&,
                             const native_financing::State&) noexcept;
struct Point final {
    Time at{};
    std::uint64_t event_sequence{};
    bool before{}, marked{}, fresh{};
    Status status{Status::unavailable};
    Money posted_equity{}, unposted_expense{}, exit_reserve{}, equity{}, peak{}, max_drawdown{};
    double max_relative_drawdown{};
};
struct Summary final {
    Status status{Status::ok};
    bool finished{}, censored{}, hard_fault{}, return_defined{}, initial_defined{}, final_defined{},
        exposure_defined{};
    std::uint64_t events{}, samples{}, quotes{}, rejected_events{};
    Time observed_end{};
    Duration observed{}, score_observed{}, score_fresh{}, fresh{}, assessed{}, increase{}, reduce{},
        capital_breach{}, risk_breach{};
    Area asset_time{}, committed_time{}, notional_time{}, score_asset_time{},
        score_committed_time{}, score_notional_time{};
    Money initial_equity{}, final_equity{}, pnl{}, peak{}, max_drawdown{}, exit_reserve{},
        unposted_expense{}, cash{}, fees{}, financing{};
    Quantity position{}, pending_buy{}, pending_sell{};
    double max_relative_drawdown{}, simple_return{}, average_score_inventory{};
};
class Evaluator final {
    Config config_{};
    Sample previous_{};
    Point point_{};
    Summary summary_{};
    bool have_previous_{}, awaiting_after_{}, started_{}, valuation_gap_{};
    std::uint64_t pending_event_{};
    EventKind pending_kind_{};
    [[nodiscard]] Status fail(Status) noexcept;
    [[nodiscard]] Status interval(const Sample&) noexcept;

  public:
    explicit Evaluator(Config);
    [[nodiscard]] Status observe(const Sample&) noexcept;
    [[nodiscard]] const Point& point() const noexcept {
        return point_;
    }
    [[nodiscard]] const Config& config() const noexcept {
        return config_;
    }
    [[nodiscard]] Summary finish(const native_actor::View&) noexcept;
};
using SampleObserver = void (*)(void*, const Sample&, const Point&) noexcept;
[[nodiscard]] Config configuration(const native_actor::Config&, Endpoint = Endpoint::scheduled);
class Runner final {
    Evaluator evaluator_;
    SampleObserver observer_{};
    void* context_{};
    std::unique_ptr<native_actor::Actor> actor_;
    bool finished_{};
    Summary result_{};
    static void account(void*, bool, const Event&, const SessionEngine&,
                        const native_financing::State&) noexcept;

  public:
    explicit Runner(native_actor::Config = {}, Endpoint = Endpoint::scheduled,
                    SampleObserver = nullptr, void* context = nullptr,
                    native_actor::Observer = nullptr, void* record_context = nullptr);
    [[nodiscard]] Status step(const native_scenario::Quote&, bool complete = true) noexcept;
    [[nodiscard]] Summary finish() noexcept;
    [[nodiscard]] const native_actor::Actor& actor() const noexcept {
        return *actor_;
    }
    [[nodiscard]] const Evaluator& evaluator() const noexcept {
        return evaluator_;
    }
};
struct Statistics final {
    std::uint64_t cases{}, eligible{}, censored{}, faults{};
    bool defined{};
    double mean{}, sample_sd{}, sharpe{}, mean_relative_drawdown{};
};
class Cohort final {
    std::array<std::uint64_t, 384> ids_{};
    Statistics stats_{};
    double m2_{};

  public:
    [[nodiscard]] Status add(std::uint64_t case_id, const Summary&) noexcept;
    [[nodiscard]] Statistics statistics() const noexcept;
};
} // namespace research::native_evaluator
