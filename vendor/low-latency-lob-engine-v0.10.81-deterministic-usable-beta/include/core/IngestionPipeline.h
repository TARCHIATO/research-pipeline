#ifndef CORE_INGESTION_PIPELINE_H
#define CORE_INGESTION_PIPELINE_H

#include <cstdint>
#include <array>
#include <iostream>
#include <optional>
#include <ostream>
#include <string>
#include "adapters/legacy/LegacySyntheticItchAdapter.h"
#include "adapters/nasdaq/NasdaqItch50Adapter.h"
#include "net/SequenceTracker.h"
#include "net/SessionIdentityGuard.h"
#include "core/ChannelRebuildCoordinator.h"
#include "core/LatencyProfiler.h"
#include "core/InterpretationExport.h"
#include "core/LobEngine.h"
#include "core/Metrics.h"
#include "protocol/StockDirectory.h"

// Ties together the full ingestion stack for offline PCAP replay:
//
//   PcapReader (mmap'd frames)
//     -> net::extract_udp_payload   (real Ethernet/VLAN/IPv4-or-IPv6/UDP parsing)
//     -> net::for_each_mold_message (MoldUDP64 de-framing: N messages/packet)
//     -> net::MultiSessionSequenceTracker (independent gap detection per feed)
//     -> legacy adapter decode -> NormalizedEvent -> LobEngine::apply
//
// This is the single place that understands the *shape* of a captured
// packet; everything downstream of it (adapter and LobEngine) only ever
// sees clean, individually length-delimited ITCH messages and never has to
// know they arrived wrapped in Ethernet/IP/UDP/MoldUDP64 at all.
//
    // Each session has an independent sequence space. The session registry is
    // reserved for the expected small number of feed channels, so the normal
    // packet path remains allocation-free. Gap handling is explicit in
    // ProfilingConfig: offline replay defaults to apply-and-mark-invalid,
    // while live callers can stop after a gap until a snapshot/recovery has
    // rebuilt the book.
class IngestionPipeline {
public:
    enum class AdapterKind { NASDAQ_ITCH50, LEGACY_SYNTHETIC };
    enum class GapPolicy {
        // Keep applying the first message received after a gap, but expose the
        // gap in Stats. This is useful for offline best-effort reconstruction.
        APPLY_AND_MARK_INVALID,
        // Do not apply any message after the first gap. A live recovery layer
        // must replace/rebuild the book before processing can resume.
        STOP_ON_GAP,
    };

    struct ProfilingConfig {
        bool enabled = false;
        uint64_t periodic_report_messages = 1'000'000;
        bool print_final_report = true;
        std::ostream* report_stream = &std::cout;
        GapPolicy gap_policy = GapPolicy::APPLY_AND_MARK_INVALID;
        core::Metrics* metrics = nullptr;
        // Optional write-ahead commit boundary for complete normalized events.
        // When present, official BookEvent publication is deferred until the
        // accepted event is committed. The caller owns the committer.
        core::INormalizedEventCommitter* normalized_event_committer = nullptr;
        // Optional independent interpretation stream. The caller owns the
        // gate and its single consumer; no engine state is exposed through it.
        core::InterpretationExportGate* interpretation_export_gate = nullptr;
        AdapterKind adapter = AdapterKind::LEGACY_SYNTHETIC;
        std::string expected_session;
        std::string expected_source_ipv4;
        std::string expected_destination_ipv4;
        std::uint16_t expected_source_port = 0;
        std::uint16_t expected_destination_port = 0;
        bool validate_network_checksums = false;
        bool buffer_during_recovery = false;
        // Source identity is configuration, not a protocol constant. A
        // pipeline instance still owns one logical channel, but multiple
        // instances can now represent independent feed/channel/day streams.
        lob::domain::FeedId feed_id{1};
        lob::domain::ChannelId channel_id{1};
        lob::domain::TradingDay trading_day{0};
        // One pipeline instance represents one logical production channel.
        // When enabled, a changed MoldUDP64 session is a rebuild boundary.
        bool enforce_session_identity = false;
        std::size_t max_sessions = 8;
        net::BoundedMessageBuffer::Limits live_buffer_limits{};
        std::function<void()> on_packet;
        std::function<void(std::string_view)> on_recovery_pending;
    };

    struct Stats {
        uint64_t packets_read = 0;
        uint64_t packets_not_udp = 0;       // non-IP/UDP traffic on the tap (ARP, etc.)
        uint64_t network_frames_malformed = 0;
        uint64_t fragmented_packets = 0;
        uint64_t packets_wrong_endpoint = 0;
        uint64_t mold_packets_malformed = 0; // truncated/corrupt MoldUDP64 framing
        uint64_t heartbeats = 0;
        uint64_t end_of_sessions = 0;
        uint64_t itch_messages_decoded = 0;
        uint64_t itch_messages_malformed = 0;
        uint64_t itch_messages_unsupported = 0;
        uint64_t transitions_rejected = 0;
        uint64_t quarantine_events = 0;
        uint64_t normalized_events_committed = 0;
        uint64_t persistence_failures = 0;
        uint64_t interpretation_events_exported = 0;
        uint64_t interpretation_export_overflows = 0;
        uint64_t interpretation_resync_requests = 0;
        bool interpretation_export_compromised = false;
        bool interpretation_resync_required = false;
        uint64_t messages_skipped_after_gap = 0;
        uint64_t messages_skipped_invalid_state = 0;
        uint64_t messages_buffered_during_recovery = 0;
        uint64_t buffered_messages_drained = 0;
        uint64_t recovery_pending_events = 0;
        uint64_t recovery_buffer_failures = 0;
        uint64_t session_replacements_detected = 0;
        uint64_t session_replacement_packets_rejected = 0;
        uint64_t session_replacements_after_clean_close = 0;
        uint64_t rebuilt_states_adopted = 0;
        uint64_t rebuilt_states_rejected = 0;
        uint64_t sessions_seen = 0;
        net::SequenceTracker::Stats sequence{};
    };

    IngestionPipeline(net::IGapRecoveryClient& recovery_client, LobEngine& engine,
                      protocol::StockDirectory& directory);
    IngestionPipeline(net::IGapRecoveryClient& recovery_client,
                      LobEngine& engine,
                      protocol::StockDirectory& directory,
                      ProfilingConfig profiling);

    // Reads and processes every packet in the given PCAP file to completion.
    // Returns the number of ITCH messages successfully dispatched.
    uint64_t process_file(const std::string& pcap_path);

    // Processes one already-extracted UDP payload. This is the live-feed seam:
    // the receiver owns socket I/O, while this class owns MoldUDP/ITCH/book
    // semantics and therefore keeps live and PCAP replay behavior identical.
    bool process_mold_packet(
        const uint8_t* payload, uint32_t length,
        std::optional<lob::domain::CaptureTimestamp> capture_timestamp = std::nullopt);

    // Exceptional control-plane seam. Automatic scheduling and backoff are
    // intentionally owned by the next Phase 4 lot.
    net::SequenceEvent retry_session(std::string_view session);
    [[nodiscard]] bool all_sessions_authoritative() const noexcept {
        return sequence_tracker_.all_sessions_authoritative();
    }

    [[nodiscard]] core::ChannelRebuildCoordinator::RequestResult
    request_channel_rebuild(
        core::ChannelRebuildCoordinator& coordinator,
        std::uint64_t now_ns) const noexcept {
        return coordinator.request(session_guard_, now_ns);
    }

    // Atomically adopts externally owned, fully rebuilt channel state after
    // the coordinator has verified source completeness and matching evidence.
    // Both replacement objects must outlive this pipeline after a successful
    // commit. The caller attaches the live publication channel before commit.
    [[nodiscard]] core::ChannelRebuildCoordinator::CommitResult
    commit_rebuilt_state(
        core::ChannelRebuildCoordinator& coordinator,
        LobEngine& rebuilt_engine,
        protocol::StockDirectory& rebuilt_directory);

    const Stats& stats() const { return stats_; }
    [[nodiscard]] const LobEngine& active_engine() const noexcept {
        return *engine_;
    }
    [[nodiscard]] bool replacement_pending() const noexcept {
        return session_guard_.state() ==
            net::SessionIdentityGuard::State::ReplacementBlocked;
    }
    [[nodiscard]] std::string_view pending_replacement_session() const noexcept {
        return session_guard_.candidate_session();
    }
    [[nodiscard]] const protocol::StockDirectory& stock_directory() const noexcept {
        return *directory_;
    }

    // Owner-thread-only snapshot seam. The writer owns any allocations and
    // serialization; consumers never receive a pointer into live engine state.
    [[nodiscard]] bool export_interpretation_snapshot(
        core::InterpretationSnapshotWriter& writer) noexcept {
        return profiling_.interpretation_export_gate != nullptr &&
               profiling_.interpretation_export_gate->export_snapshot(
                   *engine_, *directory_, writer);
    }

private:
    bool decode_and_apply(
        std::string_view session, std::uint64_t sequence,
        const std::uint8_t* data, std::uint16_t length,
        std::optional<lob::domain::CaptureTimestamp> capture_timestamp,
        bool recovered = false);
    void refresh_sequence_stats() noexcept;

    LobEngine* engine_;
    protocol::StockDirectory* directory_;
    lob::adapters::legacy::LegacySyntheticItchAdapter legacy_decoder_;
    lob::adapters::nasdaq::NasdaqItch50Adapter nasdaq_decoder_;
    net::MultiSessionSequenceTracker sequence_tracker_;
    net::SessionIdentityGuard session_guard_;
    Stats stats_;
    ProfilingConfig profiling_;
    std::optional<std::array<std::uint8_t, 4>> expected_source_ipv4_;
    std::optional<std::array<std::uint8_t, 4>> expected_destination_ipv4_;
    bool state_blocked_ = false;
};

#endif
