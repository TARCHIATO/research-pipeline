#pragma once
#include "research/native_evaluator.hpp"
#include "research/sha256.hpp"
namespace research::native_trace {
class Exporter;
}
namespace research::native_actor_journal {
inline constexpr std::string_view contract = R"WAL(RPNATIVEACTORJOURNAL001
scope offline_deterministic_simulated_venue_only single_owner_no_external_transport_no_observer_delivery no_real_broker_reconnect no_fit_no_selection_no_reserved_data G2_open
binding exact_source_and_build_contract_hashes policy_limit_epoch_closeout_endpoint full_source_config_financing33_evaluation69 replay_contract_SHA256 immutable_before_boot no_runtime_reload no_cross_build_migration
unit at_most256_contiguous_complete_quotes input_synced_before_any_step result_digest_synced_before_success finish_separate_durable_command no_raw_object_or_pointer_serialization
file exclusive_create_0600_regular_no_symlink nonblocking_exclusive_flock fsync_header_and_parent frame_length_inverse_previous_SHA256_sequence_kind_count_payload_SHA256 no_authentication_claim
recovery validate_header_binding_chain_sequence_and_command_grammar replay_from_boot_into_private_actor compare_every_committed_result_digest then_complete_one_whole_uncommitted_command no_user_callbacks_or_external_sends_on_replay
state reconstructed_M1_M2_M3_M5_Forecast_collector_C02_costs_service_outbox_simulated_venue_pending_IOCs_financing_fractions_evaluator_history_and_endpoint no_memory_snapshot O_number_of_quotes_replay
result canonical_little_endian_integer_and_IEEE754_double_field_stream actor_records_economic_points_selected_sample_witnesses_final_view_and_optional_final_summary no_padding compiler_abi_or_wall_clock_fields
tail default_reject_partial_frame explicit_truncate_incomplete_only_after_all_complete_frames_validate full_frame_bad_hash_or_grammar_never_repaired header_never_truncated
failure post_write_or_execution_error_poison_instance reopen_required no_rollback_claim malformed_preflight_no_append finish_idempotent_no_new_command duplicate_quote_batch_rejected atomic_replay_unit_not_atomic_external_execution
crash input_synced_mid_batch_applied_before_commit_and_commit_synced_tested process_exit pending_orders_and_accruals_reconstructed_same_final_fingerprint_as_uninterrupted057
performance fixed_frame_and_quote_buffers at_most256_quotes_per_two_fsyncs no_async_ack decision_math_unchanged filesystem_latency_not_low_latency_claim
activation new_E01_05_design_must_bind050_058_policy_source_finance_evaluation_endpoint_and_replay_contract_before_experimental_data E01_03_broker_adapter_and_operational_recovery_outside_scope
)WAL";
inline constexpr std::size_t batch_capacity = 256;
enum class Phase : std::uint8_t { input_synced, step_applied, command_applied, commit_synced };
// Test/diagnostic hook only. Must not reenter or mutate this single-owner object.
using Checkpoint = void (*)(void*, Phase, std::uint32_t) noexcept;
struct Observers final {
    native_evaluator::SampleObserver sample{};
    void* sample_context{};
    native_actor::Observer actor{};
    void* actor_context{};
    void (*step)(void*, const native_scenario::Quote&, const native_actor::Actor&) noexcept {};
    void* step_context{};
    void (*ready)(void*, const native_actor::Actor&) noexcept {};
    void* ready_context{};
};
struct Recovery final {
    std::uint64_t commands{}, quotes{}, verified_bytes{}, truncated_bytes{};
    bool completed_uncommitted{};
};
[[nodiscard]] provenance::Digest final_digest(const native_actor::View&,
                                              const native_evaluator::Summary&) noexcept;
// Read-only, bounded input. read() may revisit at most the last65536bytes.
class ClosedInput {
  public:
    virtual ~ClosedInput() = default;
    [[nodiscard]] virtual std::uint64_t size() const noexcept = 0;
    virtual void read(std::span<std::byte>, std::uint64_t offset) = 0;
    virtual void finish() = 0;
};
class Durable final {
    friend class research::native_trace::Exporter;
    int fd_{-1};
    ClosedInput* input_{};
    void load(std::span<std::byte>, std::uint64_t);
    std::unique_ptr<native_evaluator::Runner> runner_;
    std::uint64_t offset_{}, sequence_{};
    provenance::Digest chain_{}, last_output_{};
    provenance::Sha256 output_;
    native_evaluator::Summary result_{};
    Recovery recovery_{};
    Observers observers_{};
    bool read_only_{}, evidence_export_{};
    void (*replay_poll_)(void*){};
    void* replay_context_{};
    Checkpoint checkpoint_{};
    void* context_{};
    bool streaming_{}, busy_{}, poisoned_{}, recovering_{};
    Durable(const std::filesystem::path&, native_actor::Config, native_evaluator::Endpoint,
            bool create, TailPolicy, Checkpoint, void*, Observers = {}, bool read_only = false,
            void (*replay_poll)(void*) = nullptr, void* replay_context = nullptr,
            ClosedInput* input = nullptr, bool evidence_export = false);
    void frame(std::uint8_t, std::uint16_t, std::span<const std::byte>);
    void execute(std::uint8_t, std::uint16_t, std::span<const std::byte>);
    void preflight(std::span<const native_scenario::Quote>) const;
    void notify(Phase, std::uint32_t = 0) noexcept;
    static void record(void*, const native_actor::Record&) noexcept;
    static void point(void*, const native_evaluator::Sample&,
                      const native_evaluator::Point&) noexcept;

  public:
    ~Durable();
    Durable(const Durable&) = delete;
    Durable& operator=(const Durable&) = delete;
    [[nodiscard]] static std::unique_ptr<Durable>
    create(const std::filesystem::path&, native_actor::Config = {},
           native_evaluator::Endpoint = native_evaluator::Endpoint::scheduled, Checkpoint = nullptr,
           void* = nullptr);
    // Caller supplies expected immutable binding. A different build/config is refused.
    [[nodiscard]] static std::unique_ptr<Durable>
    open(const std::filesystem::path&, native_actor::Config = {},
         native_evaluator::Endpoint = native_evaluator::Endpoint::scheduled,
         TailPolicy = TailPolicy::reject, Checkpoint = nullptr, void* = nullptr);
    [[nodiscard]] static std::unique_ptr<Durable>
    create_observed(const std::filesystem::path&, native_actor::Config, native_evaluator::Endpoint,
                    Observers, Checkpoint = nullptr, void* = nullptr);
    // Closed files only: no append, tail repair, pending-command completion or callback delivery.
    [[nodiscard]] static std::unique_ptr<Durable>
    verify_closed(const std::filesystem::path&, native_actor::Config,
                  native_evaluator::Endpoint = native_evaluator::Endpoint::scheduled,
                  void (*resource_poll)(void*) = nullptr, void* resource_context = nullptr);
    [[nodiscard]] static std::unique_ptr<Durable>
    verify_closed_input(ClosedInput&, native_actor::Config,
                        native_evaluator::Endpoint = native_evaluator::Endpoint::scheduled,
                        void (*resource_poll)(void*) = nullptr, void* = nullptr);
    [[nodiscard]] const native_actor::Actor& actor() const noexcept {
        return runner_->actor();
    }
    void append(std::span<const native_scenario::Quote>);
    [[nodiscard]] native_evaluator::Summary finish();
    [[nodiscard]] const native_actor::View& view() const noexcept {
        return runner_->actor().view();
    }
    [[nodiscard]] const Recovery& recovery() const noexcept {
        return recovery_;
    }
    [[nodiscard]] std::uint64_t commands() const noexcept {
        return sequence_;
    }
    [[nodiscard]] provenance::Digest last_output() const noexcept {
        return last_output_;
    }
};
} // namespace research::native_actor_journal
