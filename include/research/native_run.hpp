#pragma once
#include "research/native_campaign.hpp"
#include "research/native_trace_recovery.hpp"
namespace research::native_training {
class Fitted;
}
namespace research::native_execution {
class Outcome;
class DurableOutcome;
class ArchivedOutcome;
} // namespace research::native_execution
namespace research::native_trace {
class Exporter;
class SealedTrace;
struct Receipt;
} // namespace research::native_trace
namespace research::native_run {
using Digest = provenance::Digest;
using Case = native_campaign::Case;
using Cohort = native_design::Cohort;
inline constexpr std::string_view contract = R"RUN(RPNATIVERUN062
scope E01_06_preactivation_public_fixture_only reserved_role_rejected old060_reserved_unactivated new_complete_freeze_before_experimental_data permits063_verified_public_fits no_selection_on_actual_data_campaign_or_inference_claim
phases ready training sealed_train_three_fit_tickets validation520 selected_or_stop reserved384 awaiting_inference no_bootstrap_or_G2_close missing_or_failed_case_never_skipped
binding source_build_external060_fixture_contract062_limits header197 events66_plus_previous32_SHA25632 frame130 max2000 durable_intent_before061_ticket no_auto_repair_or_key_replay pending_on_reopen_rejected
models three_canonical_recipe060_artifacts_committed_before_validation training_bundle12_ordered_hashes model_bundle_train_plus3_hashes legacy_public_hand_models_or063_verified_dataset_rows_model_source_build_envelopes before_verified_validation
selection computed_by060_on_all13x40_metric_artifacts cash_excess_and_actual_MDD cohort_family_ordinal_exact selected_simple_cash_only_in_reserved128x3 no_manual_candidate_override
metrics schema062_92bytes_case_identity_three_double_six_uint64_three_bool no_raw_object_serialization all_negative_censored_flags_retained canonical_hash_artifacts legacy_metric_or064_attested_actor_result_or065_owned_actor_WAL
resources default_RSS_peak512MiB_all_owned_file_bytes2GiB_free3GiB ceilings_only_tightenable free_floor_not_lowerable reserve512_stop_bytes check_before_mutation_or_write plus_RSS_and_space_every256_quotes_and_explicit_checkpoint cooperative_not_instantaneous_OS_memory_cap future_fit_workers_must_checkpoint
memory Darwin_MACH_TASK_BASIC_INFO_resident_size_max_bytes Linux_getrusage_peak_KiB_to_bytes unknown_sample_fail_closed no_ASAN_virtual_address_limit no_claim_between_checkpoints
storage exclusive_owner0700_0600_nofollow_flock fsync_artifact_before061_complete_before_phase_complete content_addressed_dedup_charged_once control_journals_counted quota_preflight_no_partial_scientific_write directory_sync new_session_only source_build_strict
failure budget_stop_durable_with_reason_and_pending_ticket_failed no_further_generation_or_writes_after_terminal IO_poison no_repair no_powerloss_or_hostile_owner_snapshot_rollback_guarantee
)RUN";
struct Limits final {
    std::uint64_t rss{536870912}, bytes{2147483648ULL}, free{3221225472ULL};
    constexpr bool operator==(const Limits&) const noexcept = default;
};
[[nodiscard]] bool valid(Limits) noexcept;
[[nodiscard]] std::uint64_t peak_rss();
enum class Phase : std::uint8_t {
    ready,
    training,
    validation,
    selected,
    reserved,
    awaiting_inference,
    stopped,
    failed
};
enum class Kind : std::uint8_t {
    begin = 1,
    issue,
    complete,
    seal_train,
    issue_fit,
    complete_fit,
    validation,
    select,
    reserved,
    finish,
    stop
};
struct Event final {
    std::uint64_t sequence{};
    Kind kind{};
    Case id{};
    std::uint32_t slot{}, candidate{}, baseline{};
    Digest artifact{};
    std::uint64_t bytes{};
    constexpr bool operator==(const Event&) const noexcept = default;
};
[[nodiscard]] std::string encode(const Event&);
[[nodiscard]] Event decode(std::string_view);
[[nodiscard]] std::string encode_metric(Case, const native_design::CaseMetric&);
[[nodiscard]] native_design::CaseMetric decode_metric(Case, std::string_view);
struct State final {
    Phase phase{};
    std::uint64_t sequence{};
    std::array<std::uint32_t, 3> issued{}, completed{};
    std::array<std::uint8_t, 3> fits{};
    std::array<std::uint8_t, 2196> tickets{};
    std::uint32_t pending{}, slot{}, candidate{}, baseline{};
    Case pending_case{};
    bool sealed{};
    Digest training{}, models{}, selection{}, results{};
    constexpr bool operator==(const State&) const noexcept = default;
};
class Machine final {
    State state_{};
    std::array<Digest, 2196> artifacts_{};
    std::array<Digest, 3> models_{};
    native_design::ValidationGrid grid_{};
    Status step(const Event&, std::string_view);

  public:
    [[nodiscard]] Status apply(const Event&, std::string_view payload = {});
    [[nodiscard]] const State& state() const noexcept {
        return state_;
    }
    [[nodiscard]] Digest training_bundle() const noexcept;
    [[nodiscard]] Digest model_bundle() const noexcept;
    [[nodiscard]] Digest committed_artifact(Case c) const;
    [[nodiscard]] Digest committed_model(std::uint32_t slot) const;
    [[nodiscard]] native_design::Selection selection() const noexcept {
        return native_design::select(grid_);
    }
    [[nodiscard]] Digest selection_digest() const noexcept;
    [[nodiscard]] Digest result_digest() const noexcept;
};
class Session final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Session(const std::filesystem::path&, const std::filesystem::path&, Digest, Limits, bool,
            native_trace::TraceRecovery* = nullptr, native_trace::Diagnostics = {});
    friend class research::native_trace::Exporter;
    [[nodiscard]] std::filesystem::path begin_trace_export(Case, native_trace::Diagnostics = {});
    void trace_checkpoint(std::uint64_t);
    void publish_trace(const native_trace::SealedTrace&, native_trace::Diagnostics = {});
    void abort_trace_export(native_trace::Diagnostics = {});

  public:
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    [[nodiscard]] static std::unique_ptr<Session>
    create_fixture(const std::filesystem::path& new_directory, const std::filesystem::path& frozen,
                   Digest external, Limits = {});
    [[nodiscard]] static std::unique_ptr<Session> open_fixture(const std::filesystem::path&,
                                                               const std::filesystem::path& frozen,
                                                               Digest external, Limits = {});
    // Explicit derived-only cleanup after complete read-only preflight; normal open remains strict.
    [[nodiscard]] static std::unique_ptr<Session>
    recover_trace_exports_fixture(const std::filesystem::path&, const std::filesystem::path& frozen,
                                  Digest external, native_trace::TraceRecovery&, Limits = {},
                                  native_trace::Diagnostics = {});
    void begin_train();
    void issue(Case);
    [[nodiscard]] Result<native_scenario::Quote> next();
    [[nodiscard]] native_scenario::Truth evaluator_truth() const;
    void complete_train(Case, std::string_view public_data_artifact);
    void seal_training();
    void issue_fit(std::uint32_t);
    void complete_fit(std::uint32_t, std::span<const std::byte> canonical_model);
    void complete_fit_verified(std::uint32_t, const native_training::Fitted&);
    [[nodiscard]] std::string committed_train(Case);
    void begin_validation_verified();
    void begin_validation();
    [[nodiscard]] Digest source_commitment() const;
    [[nodiscard]] Digest commitment() const noexcept;
    [[nodiscard]] std::string committed_fit(std::uint32_t);
    void reserve_execution();
    void complete_execution_verified(const native_execution::Outcome&);
    // All closed WALs retained and charged; reserve the complete next case before exposing its key.
    [[nodiscard]] std::filesystem::path reserve_actor_wal(Case);
    void actor_wal_checkpoint(std::uint64_t additional_bytes);
    void complete_durable_execution(const native_execution::DurableOutcome&);
    [[nodiscard]] std::filesystem::path reserve_archived_wal(Case);
    void archive_checkpoint(std::uint64_t additional_bytes);
    void complete_archived_execution(const native_execution::ArchivedOutcome&);
    // Reversible removal only after exact archive verification and durable case completion.
    [[nodiscard]] std::uint64_t reclaim_archived_wals();
    [[nodiscard]] std::filesystem::path archived_wal_path(Case) const;
    [[nodiscard]] std::string committed_execution(Case);
    [[nodiscard]] std::filesystem::path trace_export_path(Case) const;
    [[nodiscard]] native_trace::Receipt inspect_trace(Case);
    // Explicit deletion of reproducible derived traces only; committed WALs are retained.
    [[nodiscard]] std::uint64_t erase_trace_export(Case, native_trace::Diagnostics = {});
    [[nodiscard]] std::uint64_t trace_bytes() const noexcept;
    [[nodiscard]] std::filesystem::path actor_wal_path(Case) const;
    void complete_metric(Case, const native_design::CaseMetric&);
    [[nodiscard]] native_design::Selection select();
    void begin_reserved();
    void finish_reserved();
    void checkpoint();
    void stop(Digest);
    [[nodiscard]] const State& state() const noexcept;
    [[nodiscard]] std::uint64_t owned_bytes() const;
};
} // namespace research::native_run
