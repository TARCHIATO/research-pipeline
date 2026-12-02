#ifndef CORE_METRICS_H
#define CORE_METRICS_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ostream>

namespace core {

// Optional monitoring sink. It is detached by default, so production users
// who optimize for minimum latency pay no metrics cost on the hot path.
class Metrics {
public:
    void set_ingestion(uint64_t packets, uint64_t messages, uint64_t malformed,
                       uint64_t gaps, uint64_t duplicates, uint64_t recovered,
                       uint64_t sessions,
                       uint64_t normalized_events_committed = 0,
                       uint64_t persistence_failures = 0) noexcept {
        packets_.store(packets, std::memory_order_relaxed);
        messages_.store(messages, std::memory_order_relaxed);
        malformed_.store(malformed, std::memory_order_relaxed);
        gaps_.store(gaps, std::memory_order_relaxed);
        duplicates_.store(duplicates, std::memory_order_relaxed);
        recovered_.store(recovered, std::memory_order_relaxed);
        sessions_.store(sessions, std::memory_order_relaxed);
        normalized_events_committed_.store(
            normalized_events_committed, std::memory_order_relaxed);
        persistence_failures_.store(
            persistence_failures, std::memory_order_relaxed);
    }

    void set_publication(uint64_t archived, uint64_t ring_drops,
                         uint64_t multicast_drops, uint64_t send_failures,
                         bool compromised, uint64_t journal_write_failures = 0) noexcept {
        archived_.store(archived, std::memory_order_relaxed);
        ring_drops_.store(ring_drops, std::memory_order_relaxed);
        multicast_drops_.store(multicast_drops, std::memory_order_relaxed);
        send_failures_.store(send_failures, std::memory_order_relaxed);
        compromised_.store(compromised, std::memory_order_relaxed);
        journal_write_failures_.store(journal_write_failures, std::memory_order_relaxed);
    }

    void set_recovery(uint64_t pending_sessions, uint64_t retry_attempts,
                      uint64_t recovered_sessions,
                      uint64_t budget_exhaustions,
                      uint64_t terminal_failures) noexcept {
        recovery_pending_sessions_.store(
            pending_sessions, std::memory_order_relaxed);
        recovery_retry_attempts_.store(retry_attempts,
                                       std::memory_order_relaxed);
        recovery_recovered_sessions_.store(recovered_sessions,
                                            std::memory_order_relaxed);
        recovery_budget_exhaustions_.store(budget_exhaustions,
                                            std::memory_order_relaxed);
        recovery_terminal_failures_.store(terminal_failures,
                                           std::memory_order_relaxed);
    }

    void set_channel_rebuild(uint64_t attempts, uint64_t packets,
                             uint64_t commits, uint64_t failures) noexcept {
        rebuild_attempts_.store(attempts, std::memory_order_relaxed);
        rebuild_packets_.store(packets, std::memory_order_relaxed);
        rebuild_commits_.store(commits, std::memory_order_relaxed);
        rebuild_failures_.store(failures, std::memory_order_relaxed);
    }

    void set_interpretation_export(uint64_t exported, uint64_t overflows,
                                   uint64_t resync_requests, bool compromised,
                                   bool resync_required,
                                   uint64_t last_feed_sequence = 0,
                                   uint64_t last_journal_sequence = 0,
                                   std::size_t occupancy = 0,
                                   uint64_t consumer_latency_ns = 0,
                                   uint64_t snapshot_feed_sequence = 0) noexcept {
        interpretation_exported_.store(exported, std::memory_order_relaxed);
        interpretation_overflows_.store(overflows, std::memory_order_relaxed);
        interpretation_resync_requests_.store(resync_requests,
                                               std::memory_order_relaxed);
        interpretation_compromised_.store(compromised,
                                           std::memory_order_relaxed);
        interpretation_resync_required_.store(resync_required,
                                               std::memory_order_relaxed);
        interpretation_last_feed_sequence_.store(
            last_feed_sequence, std::memory_order_relaxed);
        interpretation_last_journal_sequence_.store(
            last_journal_sequence, std::memory_order_relaxed);
        interpretation_occupancy_.store(occupancy, std::memory_order_relaxed);
        interpretation_consumer_latency_ns_.store(
            consumer_latency_ns, std::memory_order_relaxed);
        interpretation_snapshot_feed_sequence_.store(
            snapshot_feed_sequence, std::memory_order_relaxed);
    }

    void set_interpretation_transport(
        uint64_t events_published, uint64_t snapshots_published,
        uint64_t transport_failures, uint64_t no_client_drops,
        uint64_t backpressure_disconnects, bool client_connected,
        bool snapshot_required) noexcept {
        interpretation_transport_events_.store(
            events_published, std::memory_order_relaxed);
        interpretation_transport_snapshots_.store(
            snapshots_published, std::memory_order_relaxed);
        interpretation_transport_failures_.store(
            transport_failures, std::memory_order_relaxed);
        interpretation_no_client_drops_.store(
            no_client_drops, std::memory_order_relaxed);
        interpretation_backpressure_disconnects_.store(
            backpressure_disconnects, std::memory_order_relaxed);
        interpretation_client_connected_.store(
            client_connected, std::memory_order_relaxed);
        interpretation_transport_snapshot_required_.store(
            snapshot_required, std::memory_order_relaxed);
    }

    void set_interpretation_control(
        uint64_t requests_received, uint64_t responses_queued,
        uint64_t responses_sent, uint64_t clients_accepted,
        uint64_t clients_closed, uint64_t malformed_requests,
        uint64_t handler_failures, uint64_t backpressure_disconnects,
        bool client_connected) noexcept {
        interpretation_control_requests_.store(
            requests_received, std::memory_order_relaxed);
        interpretation_control_responses_queued_.store(
            responses_queued, std::memory_order_relaxed);
        interpretation_control_responses_sent_.store(
            responses_sent, std::memory_order_relaxed);
        interpretation_control_clients_accepted_.store(
            clients_accepted, std::memory_order_relaxed);
        interpretation_control_clients_closed_.store(
            clients_closed, std::memory_order_relaxed);
        interpretation_control_malformed_.store(
            malformed_requests, std::memory_order_relaxed);
        interpretation_control_handler_failures_.store(
            handler_failures, std::memory_order_relaxed);
        interpretation_control_backpressure_.store(
            backpressure_disconnects, std::memory_order_relaxed);
        interpretation_control_client_connected_.store(
            client_connected, std::memory_order_relaxed);
    }

    void set_interpretation_replay(
        uint64_t requests_received, uint64_t batches_served,
        uint64_t frames_queued, uint64_t frames_sent,
        uint64_t responses_queued, uint64_t responses_sent,
        uint64_t unavailable_requests, uint64_t malformed_requests,
        uint64_t clients_accepted, uint64_t clients_closed,
        uint64_t backpressure_disconnects, bool client_connected) noexcept {
        interpretation_replay_requests_.store(
            requests_received, std::memory_order_relaxed);
        interpretation_replay_batches_.store(
            batches_served, std::memory_order_relaxed);
        interpretation_replay_frames_queued_.store(
            frames_queued, std::memory_order_relaxed);
        interpretation_replay_frames_sent_.store(
            frames_sent, std::memory_order_relaxed);
        interpretation_replay_responses_queued_.store(
            responses_queued, std::memory_order_relaxed);
        interpretation_replay_responses_sent_.store(
            responses_sent, std::memory_order_relaxed);
        interpretation_replay_unavailable_.store(
            unavailable_requests, std::memory_order_relaxed);
        interpretation_replay_malformed_.store(
            malformed_requests, std::memory_order_relaxed);
        interpretation_replay_clients_accepted_.store(
            clients_accepted, std::memory_order_relaxed);
        interpretation_replay_clients_closed_.store(
            clients_closed, std::memory_order_relaxed);
        interpretation_replay_backpressure_.store(
            backpressure_disconnects, std::memory_order_relaxed);
        interpretation_replay_client_connected_.store(
            client_connected, std::memory_order_relaxed);
    }

    void render_prometheus(std::ostream& output) const {
        output << "# TYPE lob_ingestion_packets_total counter\n"
               << "lob_ingestion_packets_total " << packets_.load() << '\n'
               << "lob_ingestion_messages_total " << messages_.load() << '\n'
               << "lob_ingestion_malformed_total " << malformed_.load() << '\n'
               << "lob_sequence_gaps_total " << gaps_.load() << '\n'
               << "lob_sequence_duplicates_total " << duplicates_.load() << '\n'
               << "lob_sequence_recovered_messages_total " << recovered_.load() << '\n'
               << "lob_sessions_seen " << sessions_.load() << '\n'
               << "lob_normalized_events_committed_total "
               << normalized_events_committed_.load() << '\n'
               << "lob_normalized_event_persistence_failures_total "
               << persistence_failures_.load() << '\n'
               << "lob_publication_events_archived_total " << archived_.load() << '\n'
               << "lob_publication_ring_drops_total " << ring_drops_.load() << '\n'
               << "lob_multicast_drops_total " << multicast_drops_.load() << '\n'
               << "lob_udp_send_failures_total " << send_failures_.load() << '\n'
               << "lob_journal_write_failures_total " << journal_write_failures_.load() << '\n'
               << "lob_publication_stream_compromised " << (compromised_.load() ? 1 : 0) << '\n'
               << "lob_recovery_pending_sessions " << recovery_pending_sessions_.load() << '\n'
               << "lob_recovery_retry_attempts_total " << recovery_retry_attempts_.load() << '\n'
               << "lob_recovery_recovered_sessions_total " << recovery_recovered_sessions_.load() << '\n'
               << "lob_recovery_budget_exhaustions_total " << recovery_budget_exhaustions_.load() << '\n'
               << "lob_recovery_terminal_failures_total " << recovery_terminal_failures_.load() << '\n';
        output << "lob_channel_rebuild_attempts_total " << rebuild_attempts_.load() << '\n'
               << "lob_channel_rebuild_packets_total " << rebuild_packets_.load() << '\n'
               << "lob_channel_rebuild_commits_total " << rebuild_commits_.load() << '\n'
               << "lob_channel_rebuild_failures_total " << rebuild_failures_.load() << '\n';
        output << "lob_interpretation_events_exported_total "
               << interpretation_exported_.load() << '\n'
               << "lob_interpretation_export_overflows_total "
               << interpretation_overflows_.load() << '\n'
               << "lob_interpretation_resync_requests_total "
               << interpretation_resync_requests_.load() << '\n'
               << "lob_interpretation_export_compromised "
               << (interpretation_compromised_.load() ? 1 : 0) << '\n'
               << "lob_interpretation_resync_required "
               << (interpretation_resync_required_.load() ? 1 : 0) << '\n';
        output << "lob_interpretation_last_export_feed_sequence "
               << interpretation_last_feed_sequence_.load() << '\n'
               << "lob_interpretation_last_export_commit_sequence "
               << interpretation_last_journal_sequence_.load() << '\n'
               << "lob_interpretation_ring_occupancy "
               << interpretation_occupancy_.load() << '\n'
               << "lob_interpretation_producer_consumer_latency_ns "
               << interpretation_consumer_latency_ns_.load() << '\n';
        output << "lob_interpretation_snapshot_feed_sequence "
               << interpretation_snapshot_feed_sequence_.load() << '\n';
        output << "lob_interpretation_transport_events_published_total "
               << interpretation_transport_events_.load() << '\n'
               << "lob_interpretation_transport_snapshots_published_total "
               << interpretation_transport_snapshots_.load() << '\n'
               << "lob_interpretation_transport_failures_total "
               << interpretation_transport_failures_.load() << '\n'
               << "lob_interpretation_transport_no_client_drops_total "
               << interpretation_no_client_drops_.load() << '\n'
               << "lob_interpretation_transport_backpressure_disconnects_total "
               << interpretation_backpressure_disconnects_.load() << '\n'
               << "lob_interpretation_transport_client_connected "
               << (interpretation_client_connected_.load() ? 1 : 0) << '\n'
               << "lob_interpretation_transport_snapshot_required "
               << (interpretation_transport_snapshot_required_.load() ? 1 : 0)
               << '\n';
        output << "lob_interpretation_control_requests_total "
               << interpretation_control_requests_.load() << '\n'
               << "lob_interpretation_control_responses_queued_total "
               << interpretation_control_responses_queued_.load() << '\n'
               << "lob_interpretation_control_responses_sent_total "
               << interpretation_control_responses_sent_.load() << '\n'
               << "lob_interpretation_control_clients_accepted_total "
               << interpretation_control_clients_accepted_.load() << '\n'
               << "lob_interpretation_control_clients_closed_total "
               << interpretation_control_clients_closed_.load() << '\n'
               << "lob_interpretation_control_malformed_requests_total "
               << interpretation_control_malformed_.load() << '\n'
               << "lob_interpretation_control_handler_failures_total "
               << interpretation_control_handler_failures_.load() << '\n'
               << "lob_interpretation_control_backpressure_disconnects_total "
               << interpretation_control_backpressure_.load() << '\n'
               << "lob_interpretation_control_client_connected "
               << (interpretation_control_client_connected_.load() ? 1 : 0)
               << '\n';
        output << "lob_interpretation_replay_requests_total "
               << interpretation_replay_requests_.load() << '\n'
               << "lob_interpretation_replay_batches_served_total "
               << interpretation_replay_batches_.load() << '\n'
               << "lob_interpretation_replay_frames_queued_total "
               << interpretation_replay_frames_queued_.load() << '\n'
               << "lob_interpretation_replay_frames_sent_total "
               << interpretation_replay_frames_sent_.load() << '\n'
               << "lob_interpretation_replay_responses_queued_total "
               << interpretation_replay_responses_queued_.load() << '\n'
               << "lob_interpretation_replay_responses_sent_total "
               << interpretation_replay_responses_sent_.load() << '\n'
               << "lob_interpretation_replay_unavailable_total "
               << interpretation_replay_unavailable_.load() << '\n'
               << "lob_interpretation_replay_malformed_requests_total "
               << interpretation_replay_malformed_.load() << '\n'
               << "lob_interpretation_replay_clients_accepted_total "
               << interpretation_replay_clients_accepted_.load() << '\n'
               << "lob_interpretation_replay_clients_closed_total "
               << interpretation_replay_clients_closed_.load() << '\n'
               << "lob_interpretation_replay_backpressure_disconnects_total "
               << interpretation_replay_backpressure_.load() << '\n'
               << "lob_interpretation_replay_client_connected "
               << (interpretation_replay_client_connected_.load() ? 1 : 0)
               << '\n';
    }

private:
    std::atomic<uint64_t> packets_{0}, messages_{0}, malformed_{0};
    std::atomic<uint64_t> gaps_{0}, duplicates_{0}, recovered_{0}, sessions_{0};
    std::atomic<uint64_t> normalized_events_committed_{0};
    std::atomic<uint64_t> persistence_failures_{0};
    std::atomic<uint64_t> archived_{0}, ring_drops_{0}, multicast_drops_{0}, send_failures_{0};
    std::atomic<uint64_t> journal_write_failures_{0};
    std::atomic<uint64_t> recovery_pending_sessions_{0};
    std::atomic<uint64_t> recovery_retry_attempts_{0};
    std::atomic<uint64_t> recovery_recovered_sessions_{0};
    std::atomic<uint64_t> recovery_budget_exhaustions_{0};
    std::atomic<uint64_t> recovery_terminal_failures_{0};
    std::atomic<uint64_t> rebuild_attempts_{0}, rebuild_packets_{0};
    std::atomic<uint64_t> rebuild_commits_{0}, rebuild_failures_{0};
    std::atomic<uint64_t> interpretation_exported_{0};
    std::atomic<uint64_t> interpretation_overflows_{0};
    std::atomic<uint64_t> interpretation_resync_requests_{0};
    std::atomic<bool> interpretation_compromised_{false};
    std::atomic<bool> interpretation_resync_required_{false};
    std::atomic<uint64_t> interpretation_last_feed_sequence_{0};
    std::atomic<uint64_t> interpretation_last_journal_sequence_{0};
    std::atomic<std::size_t> interpretation_occupancy_{0};
    std::atomic<uint64_t> interpretation_consumer_latency_ns_{0};
    std::atomic<uint64_t> interpretation_snapshot_feed_sequence_{0};
    std::atomic<uint64_t> interpretation_transport_events_{0};
    std::atomic<uint64_t> interpretation_transport_snapshots_{0};
    std::atomic<uint64_t> interpretation_transport_failures_{0};
    std::atomic<uint64_t> interpretation_no_client_drops_{0};
    std::atomic<uint64_t> interpretation_backpressure_disconnects_{0};
    std::atomic<bool> interpretation_client_connected_{false};
    std::atomic<bool> interpretation_transport_snapshot_required_{false};
    std::atomic<uint64_t> interpretation_control_requests_{0};
    std::atomic<uint64_t> interpretation_control_responses_queued_{0};
    std::atomic<uint64_t> interpretation_control_responses_sent_{0};
    std::atomic<uint64_t> interpretation_control_clients_accepted_{0};
    std::atomic<uint64_t> interpretation_control_clients_closed_{0};
    std::atomic<uint64_t> interpretation_control_malformed_{0};
    std::atomic<uint64_t> interpretation_control_handler_failures_{0};
    std::atomic<uint64_t> interpretation_control_backpressure_{0};
    std::atomic<bool> interpretation_control_client_connected_{false};
    std::atomic<uint64_t> interpretation_replay_requests_{0};
    std::atomic<uint64_t> interpretation_replay_batches_{0};
    std::atomic<uint64_t> interpretation_replay_frames_queued_{0};
    std::atomic<uint64_t> interpretation_replay_frames_sent_{0};
    std::atomic<uint64_t> interpretation_replay_responses_queued_{0};
    std::atomic<uint64_t> interpretation_replay_responses_sent_{0};
    std::atomic<uint64_t> interpretation_replay_unavailable_{0};
    std::atomic<uint64_t> interpretation_replay_malformed_{0};
    std::atomic<uint64_t> interpretation_replay_clients_accepted_{0};
    std::atomic<uint64_t> interpretation_replay_clients_closed_{0};
    std::atomic<uint64_t> interpretation_replay_backpressure_{0};
    std::atomic<bool> interpretation_replay_client_connected_{false};
    std::atomic<bool> compromised_{false};
};

} // namespace core

#endif
