#pragma once
#include "research/native_result.hpp"
#include "research/native_training.hpp"
namespace research::native_execution {
inline constexpr std::string_view contract = R"EXEC(RPNATIVEEXECUTION064
scope public_ticket_actor_evaluator_conformance no_reserved_activation_no_selection_no_bootstrap_no_market_profitability full_new_freeze_required_before_experimental_data
execution fixed060_candidate_config_source_finance33_eval69_and_verified063_fit_envelope_before_boot Session062_issue_fsync_then_quote_only_to_actor no_truth_family_or_key_passed_to_actor guards_costs_closeout_funding_unchanged
coverage actual_post_step_publication_or_accepted_observation per_score_1ms_interval helper060_support128_identity_model_event_clocks cash_not_applicable_zero not_permission_or_C02_counter
result RPEX064_context13_SHA256_external_source_build_dataset_models_fit_model_source_finance_evaluation_quotes_final_coverage configs_raw_model_058_economy max32768 Outcome_private_constructor_only_Executor
attestation full_quote_stream_SHA256_computed_independently_by_Session_and_Executor checked_before_commit metric_derived_from_actual_evaluator_coverage no_metric_argument_in_verified_API replay_checks_context_configs_economy_final_digest_model_bundle
failure hard_error_stops_consumes_ticket_no_success_outcome no_partial_case_restart censored_complete_results_retained no_zero_imputation not_broker_authentication_or_full_actor_WAL_replay
qualification sealed063_public_dataset_bytes_replayed_after_pinned_receipt_and_source_quote_hash_checks actual3current_fits then_fixed_public_validation_cells not_campaign520_or_reserved384
performance streaming_hashes no_per_quote_model_reload cooperative512MiB_2GiB_3GiB_scoped_session_budget audit_traces_external_to_session
)EXEC";
struct Coverage final {
    std::uint64_t tick{}, observation{}, covered{};
    Time left{}, right{};
    Observation quote{};
    PublishedForecast forecast{};
    bool learned{}, cash{};
};
using CoverageBytes = std::array<std::byte, 368>;
[[nodiscard]] CoverageBytes encode_coverage(const Coverage&) noexcept;
using CoverageObserver = void (*)(void*, const Coverage&) noexcept;
struct Hooks final {
    native_evaluator::SampleObserver sample{};
    void* sample_context{};
    native_actor::Observer actor{};
    void* actor_context{};
    CoverageObserver coverage{};
    void* coverage_context{};
    void (*ready)(void*, const native_actor::Actor&) noexcept {};
    void* ready_context{};
};
class Executor final {
  public:
    [[nodiscard]] static Outcome run(native_run::Session&, Case, Hooks = {});
};
} // namespace research::native_execution
