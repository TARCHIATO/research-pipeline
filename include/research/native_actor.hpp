#pragma once
#include "research/native_financing.hpp"
#include "research/native_risk.hpp"
#include "research/native_venue.hpp"
#include "research/outbox_dispatch.hpp"
namespace research::native_actor {
inline constexpr std::string_view contract = R"ACTOR(RPNATIVEACTOR001
scope public_conformance_single_owner_observable_quotes_only no_family_no_latent_no_reserved_key_API no_fit_no_strategy_comparison_claim
config cash_or_native_tracking limit2_4_8 epoch_public_valid source_profile049_except_declared_target_limit venue051 risk_collector052 all_guards_and_dynamic_costs_enabled
boot service_boot_calibration_actual_M1_snapshot_resume_before_tick0 first_quote_epoch_plus205 contiguous1ms quotes
calendar settle_due_before_quote_using_previous_BBO publish_M1_and_venue_quote_at_tie then_settle_every_due_before_next_quote_using_current_BBO then_optional_intent then_current_risk_sample
intent score_only no_warmup_or_liquidation_intents serialize_IOCs native_quota_and_suggested_delta_same_sign minimum_abs_child clock_after_all_current_interval_arrivals_plus16 prepare_guard_receipt_three_ns
transmission actual_outbox_two_fresh_checks actual_handoff_deadline_and_price_fee_limits latency_from_handoff no_implicit_native_regrant
risk previous_sample_for_intent_when_fresh current_complete_observed_sample_after_intent update_withdraws_vote_and_requests_cancels no_forecast_or_risk_injection
cancel venue_only_IOC_no_cancel_transport pending_cancel_requests_retained_until_real_IOC_closure no_cancel_ack_fabrication
facts accepted_optional_fill_authoritative_close_at_actual_arrival existing_source_codecs_and_same_ledger reject_any_refused_fact
finish no_new_quote_or_fake_flatten pending_or_nonflat_or_short_case_censored no_liquidation_or_financing_implemented no_return_or_Sharpe_report
duplicates exact_last_quote_no_state_change conflict_gap_incomplete_or_internal_failure_latches retain_obligations no_rollback_claim no_silent_restart
storage fixed_tables_existing_capacities_and_heap single_owner_no_WAL_in_this_increment replay_from_identical_public_quotes deterministic_records callback_observational_no_reentry
activation requires_new_E01_05_design_including050_051_052_053_and_evaluator_before_experimental_data G2_open
)ACTOR";
inline constexpr std::string_view model_contract = R"MODEL(RPNATIVEACTORMODEL001
scope supplemental_to_actor053 public_conformance_no_fit_no_selection_no_reserved_data
base_actor_contract a102ca7ee47c5ed8cfd7fa53e20f96702377f27470118ec1ef746f9d0b8c7525
policy learned_explicit_opt_in immutable_embedded_native_forecast_config_no_path_no_reload cash_tracking_require_empty_model keep_legacy_source_bytes
binding strict_canonical_RPFORECAST001 SHA256_exact_bytes instrument1 tick10000 latency100000000 horizon1000000000 max_wait0 max_quote_gap2000000 fee1000 model_available_strictly_before_case_boot
publisher source81 minimum_support128 allow_zero_reference_false native_enabled_true version_and_available_from_artifact all_C02_cost_M5_service_outbox_guards_preserved
features accepted_M1_BBO_one_publication_per_observation original_account_stamp first_source_snapshot_resets_OFI_then_contiguous_history C02_warming_not_a_feature_snapshot
math x_imbalance_spreadticks_eventOFI_over_depth_logdepth normalizer_artifact mean_intercept_plus_compensated_dot residual_second_moment_and_quantiles_from_sign_bucket_or_global_pool
failure missing_invalid_future_or_incompatible_model_rejected_before_boot unsupported_or_out_of_domain_prediction_absent_no_zero_reference_no_stale_forecast_reuse
fixture hand_authored_coefficients_and_support_counts_for_wiring_only_not_fitted_or_empirically_calibrated not_a_profitable_strategy_claim
conformance supported_full_public_case low_support_prefix numeric_reference_rel1e-12_abs1e-14 legacy_source_bytes_and_actor_tests_preserved
activation requires_new_experiment_design_including050_051_052_053_054_and_evaluator_before_train_validation_reserved G2_open
)MODEL";
enum class Policy : std::uint8_t { cash, tracking, learned };
struct Config final {
    Policy policy{Policy::tracking};
    Quantity limit{4};
    Time epoch{1000000000};
    native_forecast::Config forecast{}; // Learned policy only; immutable canonical bytes.
    native_financing::Config financing{};
    bool liquidate{}; // Opt-in: scheduled reduction during the liquidation segment.
};
[[nodiscard]] bool valid(const Config&) noexcept;
// Offline binding validates and allocates only during configuration.
[[nodiscard]] SourceConfig source_profile(const Config&);
enum class Kind : std::uint8_t {
    boot,
    market,
    submit,
    handoff,
    settlement,
    risk,
    finish,
    closeout,
    financing
};
struct View final {
    Status fault{Status::ok};
    bool finished{}, censored{};
    std::uint64_t quotes{}, submits{}, settlements{}, filled{}, source_inputs{}, events{},
        risk_version{}, cancel_requests{}, declined{}, model_unavailable{}, digest{};
    Quantity position{}, pending_buy{}, pending_sell{};
    Money cash{}, fees{};
    bool closeout_started{};
    std::uint64_t liquidation_submits{}, liquidation_settlements{};
    Quantity closeout_entry{};
    Money financing{}, debit_interest{}, credit_interest{}, stock_borrow{};
    std::uint64_t cash_postings{};
    native_financing::State funding{};
};
struct Record final {
    Kind kind{};
    Time at{};
    native_scenario::Quote quote{};
    std::uint64_t order{};
    Side side{};
    Quantity quantity{};
    Price price{};
    Money fee{};
    View state{};
    Time valid_until{};
    CashPosting cash{};
};
using Observer = void (*)(void*, const Record&) noexcept;
using AccountObserver = void (*)(void*, bool before, const Event&, const SessionEngine&,
                                 const native_financing::State&) noexcept;
// Exact inputs visible at intent(), before this quote's subsequent risk sample.
struct IntentSnapshot final {
    bool valid{}, forecast_known{}, venue_pending{}, submitted{};
    std::uint32_t tick{};
    Time at{};
    Observation observation{};
    Account account{};
    Forecast forecast{};
    TargetPublication policy{};
    CostDecision cost{};
    Permission permission{};
    Status forecast_status{Status::unavailable}, risk_status{Status::unavailable},
        native_status{Status::unavailable};
    Quantity native_remaining{}, suggested{};
    std::uint64_t risk_version{};
};
// Offline single-owner actor. Construction allocates; step uses existing bounded
// components. The observer may record facts but must never reenter the actor.
// No WAL or crash recovery is claimed; no historical reserved ledger is opened.
class Actor final {
    Config config_{};
    SourceConfig source_{};
    native_financing::Producer financier_;
    std::unique_ptr<SessionEngine> core_;
    std::unique_ptr<RecordedRuntime> runtime_;
    std::unique_ptr<native_scenario::Emitter> emitter_;
    std::unique_ptr<native_venue::Venue> venue_;
    std::unique_ptr<native_risk::Collector> collector_;
    native_scenario::Quote last_{};
    View view_{};
    IntentSnapshot intent_snapshot_{};
    Observer observer_{};
    void* context_{};
    AccountObserver account_observer_{};
    void* account_context_{};
    bool busy_{};
    std::uint64_t first_liquidation_order_{};
    void refresh() noexcept;
    void record(Kind, Time, std::uint64_t = 0, Side = Side::buy, Quantity = {}, Price = {},
                Money = {}, Time = {}, CashPosting = {}) noexcept;
    [[nodiscard]] SourceOutcome append(SourceInput);
    void strict(SourceInput);
    void settle(Time);
    void advance_financing(Time);
    void finance(Time, bool final = false);
    void intent(Time next_quote);
    [[nodiscard]] Status fail(Status) noexcept;

  public:
    explicit Actor(Config = {}, Observer = nullptr, void* context = nullptr,
                   AccountObserver = nullptr, void* account_context = nullptr);
    [[nodiscard]] Status step(const native_scenario::Quote&, bool complete = true) noexcept;
    [[nodiscard]] View finish() noexcept;
    // Explicit scheduled endpoint; incomplete/faulted cases retain observed finish.
    [[nodiscard]] View finish_terminal() noexcept;
    [[nodiscard]] const View& view() const noexcept {
        return view_;
    }
    [[nodiscard]] const SessionEngine& engine() const noexcept {
        return *core_;
    }
    [[nodiscard]] const native_forecast::State* forecast_state() const noexcept {
        return runtime_->forecast_state();
    }
    [[nodiscard]] native_financing::Config financing_config() const noexcept {
        return config_.financing;
    }
    [[nodiscard]] const IntentSnapshot* intent_snapshot() const noexcept {
        return intent_snapshot_.valid ? &intent_snapshot_ : nullptr;
    }
    [[nodiscard]] const SourceConfig& source_config() const noexcept {
        return source_;
    }
};
} // namespace research::native_actor
