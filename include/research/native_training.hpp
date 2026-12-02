#pragma once
#include "research/native_dataset.hpp"
#include "research/native_fit.hpp"
#include "research/native_run.hpp"
namespace research::native_training {
inline constexpr std::string_view contract = R"TRAIN(RPNATIVETRAINING063
scope public_synthetic_training_qualification_only three_genuine_train_only_ridge_fits no_validation_or_reserved_quotes no_profit_inference no_reserved_activation new_complete_freeze_before_experimental_data
collector fixed12_train060_cases Session062_next opaque061_key M1_Emitter RecordedRuntime_apply_observed NativeTape048 shared_features no_model_no_orders no_evaluator_truth_access exact_source_config_before_data
labels score10000_requests_each1ms latency100ms_horizon1s_wait0_gap2ms_fee1000 cutoff_strict_score_end_minus1ns retain8900_mature_per_case requests1100_unmature_not_fitted no_warmup_or_liquidation_fit no_case_cross_labels
artifact RPTD063_newline header_fixed_with_source_config_and_hashes rows767bytes_three_native_frames222_and_label_schema_status_twelve_int64 canonical_decode_recomputes_labels_identity_clock_segment_fees_and_membership no_native_struct_dump max16MiB_case
fit exactly106800_rows fixed_case_then_decision_order decoded_from_persisted_case_bytes normalize_train_only ridge0001_001_01 versions1_2_3 min512_support128 observed_loops_every256_rows callback_before_after_sort boundary_checks same_math_accumulation_no_refit
proof RPFI063_newline dataset_bundle062 row_stream_SHA256 model_SHA256 source_build slot_count_training_until typed_Fitted_private_constructor_from_actual_fit verified_validation_requires_three_bound_envelopes owner_trusted_integrity_not_remote_authentication
recovery completed_train_prefix_reloaded_from_committed_artifacts_before_fitting no_pending_reissue no_fit_restart_resume_after_partial_models_not_implemented failure_stops_and_consumes_session
limitations trained_on_public_synthetic_cases_not_economic_campaign no_actor_result_attestation_or_bootstrap no_market_qualification G2_open
)TRAIN";
struct Sample final {
    std::array<native_dataset::Frame, 3> frames{};
    data::LabelRow row{};
};
[[nodiscard]] std::string encode_sample(const Sample&);
[[nodiscard]] Sample decode_sample(std::string_view);
struct CaseInfo final {
    native_run::Case id{};
    Time epoch{}, cutoff{};
    std::uint32_t quotes{}, frames{}, requests{}, samples{};
    Digest config{}, quote_hash{}, frame_hash{}, row_hash{};
    std::string source_config;
};
struct CaseView final {
    CaseInfo info;
    std::string_view records;
};
[[nodiscard]] CaseView decode_case(std::string_view);
class Trainer final {
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    explicit Trainer(native_run::Session&);
    ~Trainer();
    Trainer(const Trainer&) = delete;
    Trainer& operator=(const Trainer&) = delete;
    [[nodiscard]] CaseInfo collect_next();
    void seal();
    [[nodiscard]] Fitted fit(std::uint32_t slot);
    [[nodiscard]] std::uint64_t samples() const noexcept;
    [[nodiscard]] Digest row_digest() const noexcept;
};
} // namespace research::native_training
