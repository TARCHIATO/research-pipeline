#pragma once
#include "research/native_trace_result.hpp"
namespace research::native_run {
class Session;
}
namespace research::native_trace {
inline constexpr std::string_view recovery_contract = R"REC68(RPNATIVETRACERECOVERY068
scope L2_E01_06_E01_05_public_fixture_only explicit_discard_derived_pending_exports no_source_ticket_repair_no_key_reissue no_strategy_math_change default_open_strict
preflight canonical_case_name completed_archived_case exact_source_build_header all_primary_archives_and_scientific_journals_valid no_active_source_ticket all_pending_inventory_valid_before_any_delete
inventory max16_pending_directories bounded_by128MiB_total_with_retained each_le8MiB only_three_gzip_names_receipt425_and_DSStore owner0700_directory0600_regular_nlink1_no_symlinks receipt_if_complete_canonical_case_source_build_format_and_remaining_stream_hashes partial_receipt_or_gzip_not_published
discard derived_only optional_trace_reproducible_after_replay no_publish_from_receipt no_rename_of_scientific_evidence recheck_snapshot_before_cleanup unlink_known_files_directory_fsync_each_then_rmdir_parent_fsync idempotent_explicit_reentry_after_process_exit
resources same512MiB_peak2GiB_owned3GiB_free readonly_preflight_no_stop_event_during_recovery actual_pending_bytes_charged no_new_generator_or_fit no_cache_or_ticket_skip
diagnostics checkpoints_noexcept_single_owner_no_reentry no_external_economic_observers controlled_process_exit_tests not_powerloss_or_IO_fault_or_hostile_owner_guarantee source_pending_and_terminal_export_remaining
)REC68";
enum class TracePhase : std::uint8_t {
    staging_created = 1,
    streams_opened,
    output_planned,
    streams_synced,
    receipt_synced,
    export_renamed,
    export_parent_synced,
    erase_renamed,
    erase_unlinked,
    recovery_unlinked,
    recovery_removed
};
using TraceCheckpoint = void (*)(void*, TracePhase, std::uint32_t) noexcept;
struct Diagnostics final {
    TraceCheckpoint hook{};
    void* context{};
    void notify(TracePhase p, std::uint32_t n = 0) const noexcept {
        if (hook)
            hook(context, p, n);
    }
};
struct TraceRecovery final {
    std::uint64_t directories{}, files{}, bytes{};
};
namespace recovery_detail {
struct FileInfo final {
    std::string name;
    std::uint64_t bytes{};
    Digest hash{};
};
struct Pending final {
    Case id{};
    std::filesystem::path path;
    std::array<FileInfo, 5> files{};
    std::size_t count{};
    std::uint64_t bytes{};
    std::string receipt;
};
[[nodiscard]] Case pending_case(std::string_view);
[[nodiscard]] Pending inspect_pending(const std::filesystem::path&);
class Storage final {
    friend class research::native_run::Session;
    static void discard(const Pending&, TraceRecovery&, Diagnostics);
};
} // namespace recovery_detail
} // namespace research::native_trace
