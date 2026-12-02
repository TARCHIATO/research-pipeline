#include "net/UnixInterpretationClientSupervisor.h"

#include <limits>
#include <ostream>
#include <stdexcept>
#include <utility>

namespace net {

using core::interpretation::ReconnectAction;
using core::interpretation::ReconnectState;
using core::interpretation::RecoveryState;

UnixInterpretationClientSupervisor::UnixInterpretationClientSupervisor(
    Config config)
    : config_(std::move(config)),
      client_(config_.client),
      lifecycle_(config_.reconnect) {
    if (config_.heartbeat_interval_ns == 0 ||
        config_.heartbeat_timeout_ms == 0) {
        throw std::invalid_argument(
            "invalid interpretation client heartbeat bounds");
    }
}

UnixInterpretationClientSupervisor::~UnixInterpretationClientSupervisor() {
    stop();
}

void UnixInterpretationClientSupervisor::add_recovery_stats(
    UnixRecoveryClientStats& destination,
    const UnixRecoveryClientStats& source) noexcept {
    destination.polls += source.polls;
    destination.replay_requests += source.replay_requests;
    destination.replay_transport_failures += source.replay_transport_failures;
    destination.replay_successes += source.replay_successes;
    destination.replay_frames_applied += source.replay_frames_applied;
    destination.snapshot_fallbacks += source.snapshot_fallbacks;
    destination.snapshot_requests += source.snapshot_requests;
    destination.snapshot_request_failures += source.snapshot_request_failures;
    destination.snapshots_completed += source.snapshots_completed;
    destination.acknowledgement_requests += source.acknowledgement_requests;
    destination.acknowledgements += source.acknowledgements;
    destination.recovery_cycles_completed +=
        source.recovery_cycles_completed;
    destination.live_resumes += source.live_resumes;
    destination.duplicate_live_frames_ignored +=
        source.duplicate_live_frames_ignored;
    destination.heartbeat_requests += source.heartbeat_requests;
    destination.heartbeat_successes += source.heartbeat_successes;
    destination.heartbeat_failures += source.heartbeat_failures;
    destination.delivery_failures += source.delivery_failures;
    destination.failures += source.failures;
}

std::uint64_t UnixInterpretationClientSupervisor::saturating_add(
    std::uint64_t left, std::uint64_t right) noexcept {
    return right > std::numeric_limits<std::uint64_t>::max() - left
        ? std::numeric_limits<std::uint64_t>::max()
        : left + right;
}

void UnixInterpretationClientSupervisor::account_generation() noexcept {
    if (generation_accounted_) return;
    add_recovery_stats(stats_.recovery, client_.stats());
    generation_accounted_ = true;
}

UnixInterpretationSupervisorStats
UnixInterpretationClientSupervisor::stats() const noexcept {
    auto result = stats_;
    if (!generation_accounted_)
        add_recovery_stats(result.recovery, client_.stats());
    return result;
}

UnixInterpretationSupervisorTick
UnixInterpretationClientSupervisor::attempt_connect(
    std::uint64_t now_ns, UnixInterpretationSupervisorTick result) {
    result.connect_attempted = true;
    ++stats_.connection_attempts;
    const bool connected_now = client_.connect();
    result.lifecycle = lifecycle_.observe_connect(now_ns, connected_now);
    if (connected_now) {
        generation_accounted_ = false;
        liveness_.next_heartbeat_ns = saturating_add(
            now_ns, config_.heartbeat_interval_ns);
        result.connected = true;
        ++stats_.connections;
        return result;
    }

    result.error = UnixInterpretationSupervisorError::ConnectFailed;
    ++stats_.connect_failures;
    if (result.lifecycle.action == ReconnectAction::Stop) {
        result.error = UnixInterpretationSupervisorError::ReconnectExhausted;
        result.terminal = true;
        ++stats_.terminal_failures;
    }
    return result;
}

UnixInterpretationSupervisorTick
UnixInterpretationClientSupervisor::disconnect_generation(
    std::uint64_t now_ns, UnixInterpretationSupervisorTick result) {
    account_generation();
    client_.close();
    result.lifecycle = lifecycle_.session_failed(now_ns);
    result.error = UnixInterpretationSupervisorError::SessionFailed;
    result.disconnected = true;
    liveness_.next_heartbeat_ns = 0;
    ++stats_.disconnects;
    if (result.lifecycle.action == ReconnectAction::Stop) {
        result.error = UnixInterpretationSupervisorError::ReconnectExhausted;
        result.terminal = true;
        ++stats_.terminal_failures;
    }
    return result;
}

UnixInterpretationSupervisorTick UnixInterpretationClientSupervisor::start(
    std::uint64_t now_ns) {
    UnixInterpretationSupervisorTick result{};
    result.lifecycle = lifecycle_.start(now_ns);
    if (result.lifecycle.action != ReconnectAction::Connect) {
        result.error = UnixInterpretationSupervisorError::InvalidState;
        result.terminal = true;
        ++stats_.terminal_failures;
        return result;
    }
    return attempt_connect(now_ns, std::move(result));
}

UnixInterpretationSupervisorTick UnixInterpretationClientSupervisor::tick(
    std::uint64_t now_ns, std::uint32_t poll_timeout_ms) {
    UnixInterpretationSupervisorTick result{};
    ++stats_.ticks;
    const auto state = lifecycle_.status().state;
    if (state == ReconnectState::Stopped) {
        result.error = UnixInterpretationSupervisorError::Stopped;
        result.terminal = true;
        return result;
    }
    if (state == ReconnectState::Exhausted) {
        result.error = UnixInterpretationSupervisorError::ReconnectExhausted;
        result.terminal = true;
        return result;
    }
    if (state == ReconnectState::Backoff) {
        result.lifecycle = lifecycle_.due(now_ns);
        if (result.lifecycle.action == ReconnectAction::Connect)
            return attempt_connect(now_ns, std::move(result));
        if (result.lifecycle.action == ReconnectAction::Stop) {
            result.error = UnixInterpretationSupervisorError::ReconnectExhausted;
            result.terminal = true;
            ++stats_.terminal_failures;
        }
        return result;
    }
    if (state != ReconnectState::Connected) {
        result.error = UnixInterpretationSupervisorError::InvalidState;
        result.terminal = true;
        ++stats_.terminal_failures;
        return result;
    }

    if (now_ns >= liveness_.next_heartbeat_ns) {
        result.heartbeat_attempted = true;
        result.heartbeat = client_.heartbeat(config_.heartbeat_timeout_ms);
        if (!result.heartbeat)
            return disconnect_generation(now_ns, std::move(result));
        liveness_.last_heartbeat_ns = now_ns;
        liveness_.last_server_kinetic_sequence =
            result.heartbeat.server_kinetic_sequence;
        liveness_.next_heartbeat_ns = saturating_add(
            now_ns, config_.heartbeat_interval_ns);
    }

    result.polled = true;
    result.session = client_.poll(poll_timeout_ms);
    const bool failed = result.session.error != UnixRecoveryClientError::None ||
        !client_.is_open() ||
        client_.recovery_status().state == RecoveryState::Failed ||
        client_.recovery_status().state == RecoveryState::Closed;
    if (!failed) return result;

    return disconnect_generation(now_ns, std::move(result));
}

void UnixInterpretationClientSupervisor::render_prometheus(
    std::ostream& output) const {
    const auto aggregate = stats();
    const auto& lifecycle = lifecycle_.status();
    const auto* sink = client_.delivery_sink();
    output << "# TYPE lob_interpretation_client_up gauge\n"
           << "lob_interpretation_client_up " << (connected() ? 1 : 0) << '\n'
           << "# TYPE lob_interpretation_client_ready gauge\n"
           << "lob_interpretation_client_ready " << (ready() ? 1 : 0) << '\n'
           << "lob_interpretation_client_generation "
           << lifecycle.generation << '\n'
           << "lob_interpretation_client_connection_attempts_total "
           << aggregate.connection_attempts << '\n'
           << "lob_interpretation_client_connections_total "
           << aggregate.connections << '\n'
           << "lob_interpretation_client_connect_failures_total "
           << aggregate.connect_failures << '\n'
           << "lob_interpretation_client_disconnects_total "
           << aggregate.disconnects << '\n'
           << "lob_interpretation_client_terminal_failures_total "
           << aggregate.terminal_failures << '\n'
           << "lob_interpretation_client_heartbeat_requests_total "
           << aggregate.recovery.heartbeat_requests << '\n'
           << "lob_interpretation_client_heartbeat_successes_total "
           << aggregate.recovery.heartbeat_successes << '\n'
           << "lob_interpretation_client_heartbeat_failures_total "
           << aggregate.recovery.heartbeat_failures << '\n'
           << "lob_interpretation_client_replay_requests_total "
           << aggregate.recovery.replay_requests << '\n'
           << "lob_interpretation_client_replay_successes_total "
           << aggregate.recovery.replay_successes << '\n'
           << "lob_interpretation_client_snapshot_fallbacks_total "
           << aggregate.recovery.snapshot_fallbacks << '\n'
           << "lob_interpretation_client_snapshots_completed_total "
           << aggregate.recovery.snapshots_completed << '\n'
           << "lob_interpretation_client_acknowledgements_total "
           << aggregate.recovery.acknowledgements << '\n'
           << "lob_interpretation_client_duplicate_frames_ignored_total "
           << aggregate.recovery.duplicate_live_frames_ignored << '\n'
           << "lob_interpretation_client_delivery_failures_total "
           << aggregate.recovery.delivery_failures << '\n'
           << "lob_interpretation_client_delivery_queue_records "
           << (sink == nullptr ? 0 : sink->queued_records()) << '\n'
           << "lob_interpretation_client_delivery_queue_capacity "
           << (sink == nullptr ? 0 : sink->queue_capacity()) << '\n'
           << "lob_interpretation_client_delivery_rejections_total "
           << (sink == nullptr ? 0 : sink->rejection_count()) << '\n'
           << "lob_interpretation_client_delivery_producer_waits_total "
           << (sink == nullptr ? 0 : sink->producer_wait_count()) << '\n'
           << "lob_interpretation_client_delivery_producer_timeouts_total "
           << (sink == nullptr ? 0 : sink->producer_timeout_count()) << '\n'
           << "lob_interpretation_client_delivery_output_failed "
           << (sink != nullptr && sink->failed() ? 1 : 0) << '\n'
           << "lob_interpretation_client_delivery_records_persisted_total "
           << (sink == nullptr ? 0 : sink->persisted_records()) << '\n'
           << "lob_interpretation_client_delivery_active_segment_records "
           << (sink == nullptr ? 0 : sink->current_segment_records()) << '\n'
           << "lob_interpretation_client_delivery_active_segment_bytes "
           << (sink == nullptr ? 0 :
               sink->current_segment_committed_bytes()) << '\n'
           << "lob_interpretation_client_delivery_rotation_failures_total "
           << (sink == nullptr ? 0 : sink->rotation_failure_count()) << '\n'
           << "lob_interpretation_client_delivery_rotations_total "
           << (sink == nullptr ? 0 : sink->rotation_success_count()) << '\n'
           << "lob_interpretation_client_delivery_transaction_active "
           << (sink != nullptr && sink->transaction_active() ? 1 : 0) << '\n'
           << "lob_interpretation_client_delivery_catalog_segments "
           << (sink == nullptr ? 0 : sink->segment_catalog_segments()) << '\n'
           << "lob_interpretation_client_delivery_catalog_capacity_remaining "
           << (sink == nullptr ? 0 :
               sink->segment_catalog_capacity_remaining()) << '\n'
           << "lob_interpretation_client_delivery_output_failures_total "
           << (sink == nullptr ? 0 : sink->failure_count()) << '\n'
           << "lob_interpretation_client_last_server_sequence "
           << liveness_.last_server_kinetic_sequence << '\n';
}

void UnixInterpretationClientSupervisor::stop() noexcept {
    account_generation();
    client_.shutdown();
    liveness_.next_heartbeat_ns = 0;
    if (lifecycle_.status().state != ReconnectState::Stopped) lifecycle_.stop();
}

}  // namespace net
