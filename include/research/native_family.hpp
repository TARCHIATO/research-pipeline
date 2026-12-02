#pragma once
#include "research/native_actor_journal.hpp"
namespace research::native_family {
inline constexpr std::string_view contract = R"FAMILY(RPNATIVEFAMILY001
scope public_ordinal0_conformance_matrix8families_times6variants cash_tracking2_tracking4_tracking8_handwritten_learned4_hold4 no_fit_no_selection_no_reserved_root_no_cohort_Sharpe G2_open
binding immutable_public_family_ordinal_epoch_variant canonical_actor_source_financing33_evaluation69_model_if_learned exact_hashes_before_boot requires_new_E01_05_including050_059_before_experimental_data
actor observable_Quote_only no_Truth_family_key_or_oracle_passed_to_actor same_050_generator_unmodified_no_depth_overrides truth_checked_and_exported_after_actor_step callback_no_reentry
variants cash_limit4 tracking_limits2_4_8 learned_limit4 hold_tracking4_without_scheduled_closeout all_financing_ACT365F_interval1s_debit5pct_credit2pct_borrow10pct scheduled_evaluation_endpoint no_guard_or_cost_disabling
witness contiguous_complete_80636_quotes warmup65636_score10000_liquidation5000 correct_clock_depth_spread_volume_latent_continuity_bias_move_gate_scheduled_gap_reflection_regime exact_integer_counters
oracle evaluator_only_conditional_one_step_mid_delta_numerator_over1e6 integrates_up_down_stay_and_reflection_with_known_scheduled_gap previous_latent_before_price_update not_actor_forecast no_positivity_or_null_unpredictability_claim_at_reflecting_boundaries
output same_observable_and_truth_digest_per_family_across_variants raw_quote_codec73 truth_csv separate_from_actor_source sparse_actor_records_except_last_warmup_anchor economic_points_all_pre_post_since_score negative_and_censored_results_retained
eligibility evaluator057_flags_unchanged conformance_ok_requires_witness_complete_actor_healthy_no_warmup_trade cash_no_orders no_censored_zero_imputation hold_may_end_nonflat no_guaranteed_liquidation
performance fixed_monitor_and_stream_hash_storage no_hot_model_reload generator_and_monitor_outside_actor_truth_callback_observational construction_and_binding_allocate no_WAL_replay_in_matrix058_unchanged
qualification public_generator_parameters_not_empirically_identified no_new_economic_campaign_paired_inference_or_market_profitability_claim eight_families_are_shared_reproducible_public_cases_not_independent_policy_replications
)FAMILY";
enum class Variant : std::uint8_t { cash, tracking2, tracking4, tracking8, learned4, hold4 };
inline constexpr std::size_t variants = 6, cells = 48;
struct Config final {
    native_scenario::PublicId source{};
    Variant variant{Variant::tracking4};
    native_forecast::Config model{};
};
[[nodiscard]] native_actor::Config actor_config(const Config&);
[[nodiscard]] bool valid(const Config&) noexcept;
[[nodiscard]] std::string binding(const Config&);
struct Witness final {
    Status status{Status::ok};
    std::uint64_t quotes{}, warmup{}, score{}, liquidation{}, stress{}, thin{}, gaps{},
        reflections{}, flips{}, zero_flow{}, max_abs_step{}, squared_score_delta{};
    std::int64_t score_delta{}, score_expected_numerator{}, liquidation_expected_numerator{};
    constexpr bool operator==(const Witness&) const noexcept = default;
};
struct TruthPoint final {
    native_scenario::Truth truth{};
    std::int64_t expected_numerator{}, realized_delta{};
};
class Monitor final {
    native_scenario::PublicId source_{};
    Witness witness_{};
    std::int32_t mid_{}, latent_{};
    std::uint64_t previous_bid_{1000}, previous_ask_{100};
    [[nodiscard]] Status fail(Status) noexcept;

  public:
    explicit Monitor(native_scenario::PublicId);
    [[nodiscard]] Result<TruthPoint> observe(const native_scenario::Quote&,
                                             const native_scenario::Truth&) noexcept;
    [[nodiscard]] const Witness& witness() const noexcept {
        return witness_;
    }
};
struct ResultCase final {
    Status status{Status::ok};
    bool complete{};
    Witness witness{};
    native_actor::View actor{};
    native_evaluator::Summary evaluation{};
    provenance::Digest quotes{}, truth{}, final_state{};
};
// Called after the actor has consumed only its Quote. Trusted, observational, no reentry.
using Observer = void (*)(void*, const native_scenario::Quote&, const TruthPoint&) noexcept;
class Driver final {
    Config config_{};
    native_scenario::Generator generator_;
    Monitor monitor_;
    provenance::Sha256 quote_hash_, truth_hash_;
    std::unique_ptr<native_evaluator::Runner> runner_;
    Observer observer_{};
    void* context_{};
    bool busy_{}, finished_{}, warmup_fault_{};
    Status status_{Status::ok};
    ResultCase result_{};

  public:
    explicit Driver(Config, Observer = nullptr, void* = nullptr,
                    native_evaluator::SampleObserver = nullptr, void* = nullptr,
                    native_actor::Observer = nullptr, void* = nullptr);
    [[nodiscard]] Status step() noexcept;
    [[nodiscard]] ResultCase finish() noexcept;
    [[nodiscard]] const native_actor::Actor& actor() const noexcept {
        return runner_->actor();
    }
    [[nodiscard]] const Config& config() const noexcept {
        return config_;
    }
};
} // namespace research::native_family
