#pragma once
#include "research/native_archive.hpp"
#include "research/native_trace_recovery.hpp"
#include "research/native_trace_result.hpp"
namespace research::native_trace {
inline constexpr std::string_view contract = R"TRACE67(RPNATIVETRACE067
scope L2_E01_06_E01_05_public_only managed_live_no_CSV_no_hooks archive066_evidence_only no_new_keys_no_private_activation_no_math_change
export committed_case_only replay_every058_command_and_final_economy_then_coverage064_hash_and_duration compare original artifact before_publish private_internal_callbacks_no_arbitrary_replay_observers
format three_gzip_single_members timeline_points_frozen059_CSV_no_headers_score_points_precision17_classic coverage064_binary no_raw_spool mtime0_level6 source_build_case_archive_hash_bound_receipt425
transaction owned0700_pending_directory three0600_gzip_files_synced receipt_synced directory_synced atomic_rename_parent_synced no_partial_trace_published source_WAL_readonly_no_control_events_or_ticket_changes
quota no_default_CSV full8MiB_reservation_before_export actual_physical_bytes_in_Session max8MiB_per_export_64MiB_raw max128MiB_retained default512MiB_RSS_2GiB_owned_3GiB_free unchanged resource_poll_per_chunk_and_batch
retention explicit_verify_then_erase_only_derived_trace source_archive_never_deleted regeneration_by_replay no_claim_all904_CSV_retained cache_full_refuses_before_output no_auto_eviction
failure in_process_abort_removes_only_known_staging_files physical_limits_do_not_skip_case crash_pending_trace_directory_reopen_rejected_no_auto_repair source_pending_recovery_and_full_runner_faults_remaining
)TRACE67";
class ManagedExecutor final {
  public:
    [[nodiscard]] static native_execution::ArchivedOutcome run(native_run::Session& s, Case c) {
        return native_execution::ArchiveExecutor::run(s, c, {});
    }
};
class Exporter final {
  public:
    [[nodiscard]] static Receipt run(native_run::Session&, Case, Diagnostics = {});
};
} // namespace research::native_trace
