#pragma once
#include "research/native_family.hpp"
#include <array>
#include <filesystem>
#include <span>
#include <vector>
namespace research::native_design {
using Digest = provenance::Digest;
inline constexpr std::string_view contract = R"DESIGN(RPNATIVECOMPARATIVE060
scope E01_05_new_freeze_after050_059 no049_reactivation no035_reopening no_experimental_quotes_fits_bootstrap_or_selection_on_actual_data no_activation_or_case_key_API_in060 G2_open
binding exact_component_contracts_source_templates_financing33_evaluation69_training_recipe_candidate_registry_metrics_budget_and_verified059_inventory actual1744files_including_receipt streamed_SHA256_before_reserved_freeze owner_trusted_integrity_not_authentication
cohorts train_mask7_n4_total12 validation_mask47_n8_total40 reserved_mask255_n16_total128 fresh_keys_namespace060 common_exogenous_case_key_across_policies deterministic_shared_warmup conditional_replication only_families_not_used_in_fit_or_selection_not_unseen_to_developer
calendar epoch_train1s_validation3000s_reserved9000s slots100s warmup65636_score10000_liquidation5000_cadence1ms available_plus205ns score10s_total15s scheduled_terminal_clock model_available2000s split_validation3000s_test9000s_end24000s
fit exactly3_train_only_ridge0.001_0.01_0.1 versions1_2_3 min_rows512_min_bucket128_max_z8_variance_floor1e-12 labels100ms_latency_1s_horizon_wait0_gap2ms_fee1000 query_every_1ms_score_maturity_strictly_before_score_end 8900_requests_per_complete_case no_handwritten_model_substitution no_refit_after_validation
candidates simple1_3_limits2_4_8 learned4_12_ridge_by_limit_grid cash13_limit4 all_declared_financing_ACT365F_1s_debit5pct_credit2pct_borrow10pct closeout_active guards_and_costs_unchanged model_hashes_unknown_until_fits_then_commit_before_validation
coverage score_time_fraction actual_supported_publication_origin_learned_reason_ok_matching_identity_model_source81_support128_available_and_valid_interval or_reference_fresh_observation not_core_permission_uptime not_C02_model_unavailable_counter integrate1ms_observable_intervals unknown_uncovered min95pct_each_case cash_not_applicable
metrics raw_return057_minus_same_case_cash_for_comparative_mean_and_Sharpe no_annualization_sample_SD_n_minus1 actual_equity_MDD_not_cash_adjusted event_sampled_relative_MDD_including_liquidation score_mean_abs_inventory all_case_flags_checked no_excluded_or_censored_zero_imputation no_breach_allowed_for_eligibility min_SD1e-12
selection validation_only_all40_exact_family_ordinal_rows positive_cash_excess_mean_defined_excess_Sharpe_no_censor_hardfault_capital_or_risk_breach closest_simple_mean_exposure_then_ID nonzero_global_reference_exposure max_relative_exposure_gap_per_family10pct zero_zero_family_gap0 mean_MDD_le_reference_tol1e-12 maximize_mean_then_Sharpe_then_ID no_eligible_stop_before_reserve no_posthoc_rescale
inference future_paired_stratified_whole_trajectory_percentile_bootstrap4095 same_indices_all_metrics equal_family_weights alpha0.05_Bonferroni3_one_sided quantile_ceil_Bp_minus1 lower_index68_upper4026 p95_sample128_index121 asymptotic_not_finite_sample_guarantee not_computed_by060
goal reserved128_selected_and_locked_simple_and_cash no_new_search all_eligible matched_family_exposure95pct_coverage risk_capital_breach0 net_cash_excess_mean_lower_gt0_excess_Sharpe_delta_lower_gt0_mean_MDD_delta_upper_lt0 p95_and_worst_MDD_nonworse_tol1e-12 criteria_met_not_G2_closure
budgets train12_fit3_validation520_reserved384_bootstrap4095 memory512MiB_new_artifacts2GiB_free3GiB retention_all_keys_bindings_summaries_model_data first_reserved_ordinal_each_family_selected_and_simple_WAL16_plus_all_faults stop_and_consume_on_failure future_runner_enforcement_required
storage exclusive_new_directory_owner0600_seed_root_and_artifacts fsync_files_marker_last_directory_and_parent canonical_manifest_SHA256_external_commit read_verify_no_auto_repair_no_overwrite public_fixture_root_separate_reserved_getentropy root_not_printed no_secret_inaccessible_to_owner_claim
activation future_E01_06_requires_attested_private_seed_generator_dataset_training_selection_inference_runtime_budget_and_durable_tickets before_any_key_delivery source_or_scientific_behavior_change_requires_review_and_new_freeze_before_data
)DESIGN";
enum class Cohort : std::uint8_t { train, validation, reserved };
enum class Policy : std::uint8_t { simple, learned, cash };
struct Candidate final {
    std::uint32_t id{};
    Policy policy{};
    Quantity limit{};
    std::uint32_t model_slot{}, ridge_ppb{};
    bool selectable{};
    constexpr bool operator==(const Candidate&) const noexcept = default;
};
[[nodiscard]] const std::array<Candidate, 13>& candidates() noexcept;
[[nodiscard]] std::uint32_t mask(Cohort) noexcept;
[[nodiscard]] std::uint32_t per_family(Cohort) noexcept;
[[nodiscard]] std::uint32_t count(Cohort) noexcept;
[[nodiscard]] Result<Time> epoch(Cohort, std::uint32_t, std::uint32_t) noexcept;
[[nodiscard]] learning::TrainingConfig training_config(std::uint32_t);
[[nodiscard]] native_actor::Config actor_config(std::uint32_t, Time,
                                                const native_forecast::Config& = {});
[[nodiscard]] std::string specification();
inline constexpr std::uint64_t score_ns = 10000000000ULL, total_ns = 15000000000ULL;
[[nodiscard]] std::uint64_t reference_coverage(const Observation&, Time, Time) noexcept;
[[nodiscard]] std::uint64_t forecast_coverage(const PublishedForecast&, Identity, Digest,
                                              std::uint64_t model_version,
                                              std::uint64_t observation, Time, Time) noexcept;
struct CaseMetric final {
    std::uint32_t family{}, ordinal{};
    double simple_return{}, mdd{}, exposure{};
    std::uint64_t observed_ns{total_ns}, fresh_ns{total_ns}, scored_ns{score_ns},
        covered_ns{score_ns}, capital_breach_ns{}, risk_breach_ns{};
    bool return_defined{true}, censored{}, hard_fault{};
};
struct Statistics final {
    bool metrics_defined{}, sharpe_defined{}, constraints_ok{}, coverage_ok{}, cash_adjusted{};
    std::uint32_t rows{}, censored{}, faults{}, breaches{}, uncovered{};
    double mean{}, sd{}, sharpe{}, mean_mdd{}, mdd95{}, worst_mdd{}, mean_exposure{};
    std::array<double, 8> family_exposure{};
};
[[nodiscard]] Statistics aggregate(std::span<const CaseMetric>, Cohort, std::uint32_t,
                                   std::span<const CaseMetric> cash = {}) noexcept;
[[nodiscard]] double exposure_gap(const Statistics&, const Statistics&, Cohort) noexcept;
using ValidationGrid = std::array<std::array<CaseMetric, 40>, 13>;
struct Selection final {
    std::uint32_t candidate{}, baseline{};
    double exposure_gap{};
    std::array<Statistics, 13> statistics{};
};
[[nodiscard]] Selection select(const ValidationGrid&) noexcept;
[[nodiscard]] Result<std::uint32_t> quantile_index(std::uint32_t, std::uint32_t,
                                                   std::uint32_t) noexcept;
struct Bounds final {
    bool valid{};
    std::uint32_t replicates{};
    double net_lower{}, sharpe_delta_lower{}, mean_mdd_delta_upper{};
};
enum class Goal : std::uint8_t { inconclusive, not_demonstrated, criteria_met };
[[nodiscard]] Goal assess_reserved(std::span<const CaseMetric>, std::span<const CaseMetric>,
                                   std::span<const CaseMetric>, const Selection&, Bounds) noexcept;
struct Artifact final {
    std::string name, bytes;
};
[[nodiscard]] std::vector<Artifact> components();
class VerifiedInventory final {
    Digest digest_{};
    std::uint32_t files_{};
    std::uint64_t bytes_{};
    bool reference059_{};
    VerifiedInventory(Digest d, std::uint32_t f, std::uint64_t b)
        : digest_(d), files_(f), bytes_(b) {}
    friend VerifiedInventory verify_inventory(const std::filesystem::path&, std::string_view,
                                              Digest);
    friend VerifiedInventory verify_reference059(const std::filesystem::path&);

  public:
    [[nodiscard]] Digest digest() const noexcept {
        return digest_;
    }
    [[nodiscard]] std::uint32_t files() const noexcept {
        return files_;
    }
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] bool reference059() const noexcept {
        return reference059_;
    }
};
[[nodiscard]] Digest file_hash(const std::filesystem::path&);
[[nodiscard]] VerifiedInventory verify_inventory(const std::filesystem::path&, std::string_view,
                                                 Digest);
[[nodiscard]] VerifiedInventory verify_reference059(const std::filesystem::path&);
[[nodiscard]] std::string_view reference_inventory() noexcept;
enum class Role : std::uint8_t { public_fixture, reserved_synthetic };
struct Frozen final {
    Role role{};
    Digest campaign{}, root_commit{}, creator{}, creator_build{}, evidence{}, artifacts{},
        external{};
    std::uint32_t verified_files{};
    std::uint64_t verified_bytes{};
    bool reference059{};
    constexpr bool operator==(const Frozen&) const noexcept = default;
};
[[nodiscard]] Frozen freeze_fixture(const std::filesystem::path&, std::string_view,
                                    const VerifiedInventory&);
[[nodiscard]] Frozen freeze_reserved(const std::filesystem::path&, std::string_view,
                                     const VerifiedInventory&);
[[nodiscard]] Frozen load(const std::filesystem::path&, Digest);
} // namespace research::native_design
