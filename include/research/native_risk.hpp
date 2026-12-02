#pragma once
#include "research/native_scenario.hpp"
namespace research::native_risk {
inline constexpr std::string_view contract = R"RISK(RPNATIVEOBSERVEDRISK001
scope public_conformance_only single_owner_source_WAL_coordinator fixed_identity_lot1 no_latent_no_depth_as_volume_no_reserved_data
input accepted_clocked_batch_published_quote exact_cadence_from_explicit_first_available canonical_source_bytes caller_attests_complete_interval
volume sum_ExecuteOrder_quantity_once normalized_applied_valid_same_source_instrument contiguous_export_and_feed_sequence exchange_within_previous_available_to_current_available
quote accepted_event_witness valid_full_snapshot_same_identity current_available last_normalized_exchange consecutive_quote_sequence
output first_explicit_restart_ignores_prebaseline_volume subsequent_sample_begin_previous_quote_available complete_true observed_volume exact_existing_schema8 clock_envelope_no_raw_source
duplicate exact_canonical_market_quote_event_witness_and_completeness no_input_no_credit conflict_latches
failure latches_no_interpolation emit_incomplete_sample_withdrawal_through_existing_producer explicit_new_collector_and_restart_required source_owner_must_journal_even_withdrawal
ordering market_then_sample risk_update_withdraws_native_grant_and_working_orders no_implicit_regrant no_cadence_bypass previously_handed_off_facts_remain_obligations
persistence no_own_WAL reconstruct_by_replaying_identical_accepted_market_frames_and_sample_frames no_side_effect_on_account
activation requires_new_experimental_design_including050_051_052_and_full_evaluator_before_train_validation_reserved G2_open
)RISK";
struct Plan final {
    Status status{Status::unavailable};
    bool emit{};
    SourceInput input{};
};
struct View final {
    Status fault{Status::ok};
    std::uint64_t quotes{}, samples{}, volume{}, export_sequence{}, feed_sequence{};
    Time end{};
};
// A trusted source owner supplies the accepted account observation witness and
// completeness attestation. It MUST journal/apply emitted failure inputs too.
// Reconstruct by replay; never interpret a local collector reset as risk grant.
class Collector final {
    BridgeConfig bridge_{};
    Duration cadence_{};
    Time first_{};
    View view_{};
    Observation previous_{};
    std::uint64_t accepted_event_{}, source_sequence_{};
    provenance::Digest last_hash_{};
    bool last_complete_{};

  public:
    Collector(const SourceConfig&, Time first_available);
    [[nodiscard]] Plan prepare(const SourceInput& accepted_market, const Observation&,
                               std::uint64_t accepted_event, bool complete) noexcept;
    [[nodiscard]] const View& view() const noexcept {
        return view_;
    }
};
} // namespace research::native_risk
