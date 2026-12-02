#pragma once
#include "research/native_execution.hpp"
#include "research/native_wal_result.hpp"
namespace research::native_execution {
inline constexpr std::string_view wal_contract = R"WAL65(RPNATIVEWAL065
scope L2_E01_06_E01_05_public_only no_private_activation_no_selection_no_bootstrap_no_Sharpe fresh_complete_freeze_required_before_experimental_data
execution verified063_fits fixed060_configs Session062_reserves_whole_WAL_before_ticket then058_input_fsync_before_actor_batch_le256 result_fsync_after_batch live_readonly_hooks_no_economic_callbacks_on_replay
storage Session_owned_wal_directory_0700_files0600_nofollow_single_link fixed_case_name result_RPWX065_binds_inner064_plus_WAL_SHA256_bytes316commands_last_output all_closed_WALs_retained_no_deletion default512MiB_peak2GiB_owned3GiB_free_unchanged
quota full_case_upper_bound_before_key_exposure preflight_each_input_and_commit_pair plus_result_and_stop reserve checkpoint_per256quotes_and_replay_batch no_cross_process_waiting_heap audit_CSVs_remain_external
reopen streaming_validate_owned_file_set_size_mode_owner_header_source_build_contract_configs_chain_grammar315input_batches_finish_commits_full_quote_SHA final_WAL_SHA no_actor_reexecution_hidden_in_Session_open
replay explicit_verify_closed_O_RDONLY no_tail_repair_no_pending_commit_no_economic_callback_delivery no_key_issue_or_next recompute_every_command_output_and_final058_economy resource_only_poll_each_batch healthy_Session_state_and_bytes_unchanged
failure hard_error_stops_consumes_ticket retains_partial_WAL no_partial_Session_resume no_automatic_reissue no_hostile_owner_authentication_or_broker_recovery
qualification pinned063_public_data_three_actual_fits_per_build fixed_public_validation13_2_5 current_code_source_compatibility_then_fresh_process_images_for_execution_and_each_readonly_replay no_private_validation520_or_reserve384
capacity raw_WALs_for_full904cases_exceed2GiB future_lossless_retention_or_refrozen_resource_design_required_before_private_campaign CSV_retention_pending
)WAL65";
inline std::uint64_t selected_version(const native_design::Candidate& c) {
    if (c.policy != native_design::Policy::learned)
        return 0;
    if (c.model_slot >= 3)
        throw std::invalid_argument("wal065 learned model slot");
    return c.model_slot + 1;
}
struct Replay final {
    Digest wal{}, final{};
    std::uint64_t bytes{}, commands{}, quotes{};
};
class WalExecutor final {
  public:
    [[nodiscard]] static DurableOutcome run(native_run::Session&, Case, Hooks = {});
    [[nodiscard]] static Replay verify(native_run::Session&, Case);
};
} // namespace research::native_execution
