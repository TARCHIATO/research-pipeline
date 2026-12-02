#include "core/InterpretationRecoveryStateMachine.h"

namespace core::interpretation {

InterpretationRecoveryStateMachine::InterpretationRecoveryStateMachine()
    : InterpretationRecoveryStateMachine(Config{}) {}

InterpretationRecoveryStateMachine::InterpretationRecoveryStateMachine(
    Config config) {
    status_.state = config.await_initial_snapshot
        ? RecoveryState::AwaitingSnapshot
        : RecoveryState::Live;
}

RecoveryDecision InterpretationRecoveryStateMachine::fail(
    RecoveryError error) noexcept {
    status_.state = RecoveryState::Failed;
    status_.last_error = error;
    ++status_.failures;
    return {RecoveryAction::Stop, error, status_.pending_sequence};
}

RecoveryDecision InterpretationRecoveryStateMachine::require_acknowledgement(
    std::uint64_t sequence) noexcept {
    status_.pending_sequence = sequence;
    status_.state = RecoveryState::AcknowledgementRequired;
    status_.last_error = RecoveryError::None;
    return {RecoveryAction::Acknowledge, RecoveryError::None, sequence};
}

RecoveryDecision InterpretationRecoveryStateMachine::observe_stream(
    const StreamConsumeResult& stream,
    const ConsumerStatus& consumer) noexcept {
    if (status_.state == RecoveryState::Closed)
        return {RecoveryAction::Stop, RecoveryError::Closed, 0};
    if (status_.state == RecoveryState::Failed)
        return {RecoveryAction::Stop, status_.last_error,
                status_.pending_sequence};
    if (stream.fatal) return fail(RecoveryError::StreamFailed);

    if (status_.state == RecoveryState::AwaitingSnapshot) {
        if (consumer.state == ConsumerState::Live) {
            ++status_.snapshots_completed;
            return require_acknowledgement(consumer.last_kinetic_sequence);
        }
        return {};
    }
    if (status_.state != RecoveryState::Live) return {};
    if (stream.resync_required ||
        consumer.state == ConsumerState::ResyncRequired) {
        status_.pending_sequence = consumer.last_kinetic_sequence;
        status_.state = RecoveryState::ReplayRequired;
        status_.last_error = RecoveryError::None;
        return {RecoveryAction::RequestReplay, RecoveryError::None,
                status_.pending_sequence};
    }
    return {};
}

RecoveryDecision InterpretationRecoveryStateMachine::mark_replay_started() noexcept {
    if (status_.state != RecoveryState::ReplayRequired)
        return fail(RecoveryError::InvalidTransition);
    status_.state = RecoveryState::ReplayInFlight;
    ++status_.replay_attempts;
    return {};
}

RecoveryDecision InterpretationRecoveryStateMachine::observe_replay(
    const ReplayConsumeResult& replay,
    const ConsumerStatus& consumer) noexcept {
    if (status_.state != RecoveryState::ReplayInFlight)
        return fail(RecoveryError::InvalidTransition);
    if (replay.recovered && consumer.state == ConsumerState::Live &&
        consumer.last_kinetic_sequence >= status_.pending_sequence) {
        ++status_.replay_successes;
        return require_acknowledgement(consumer.last_kinetic_sequence);
    }
    if (replay.snapshot_required) {
        status_.state = RecoveryState::SnapshotRequired;
        status_.last_error = RecoveryError::ReplayFailed;
        ++status_.snapshot_fallbacks;
        return {RecoveryAction::RequestSnapshot, RecoveryError::ReplayFailed,
                status_.pending_sequence};
    }
    return fail(RecoveryError::ReplayFailed);
}

RecoveryDecision
InterpretationRecoveryStateMachine::mark_snapshot_request_started() noexcept {
    if (status_.state != RecoveryState::SnapshotRequired)
        return fail(RecoveryError::InvalidTransition);
    status_.state = RecoveryState::SnapshotRequestInFlight;
    return {};
}

RecoveryDecision InterpretationRecoveryStateMachine::observe_snapshot_request(
    const InterpretationControlResponse& response) noexcept {
    if (status_.state != RecoveryState::SnapshotRequestInFlight)
        return fail(RecoveryError::InvalidTransition);
    if (response.status != ControlResponseStatus::ResyncRequired ||
        !response.resync_required) {
        return fail(RecoveryError::SnapshotRequestRejected);
    }
    status_.state = RecoveryState::AwaitingSnapshot;
    status_.last_error = RecoveryError::None;
    return {};
}

RecoveryDecision InterpretationRecoveryStateMachine::observe_acknowledgement(
    const InterpretationControlResponse& response) noexcept {
    if (status_.state != RecoveryState::AcknowledgementRequired)
        return fail(RecoveryError::InvalidTransition);
    if (response.resync_required ||
        response.status == ControlResponseStatus::ResyncRequired) {
        status_.state = RecoveryState::SnapshotRequired;
        status_.last_error = RecoveryError::AcknowledgementRejected;
        ++status_.snapshot_fallbacks;
        return {RecoveryAction::RequestSnapshot,
                RecoveryError::AcknowledgementRejected,
                status_.pending_sequence};
    }
    if (response.status != ControlResponseStatus::Ok)
        return fail(RecoveryError::AcknowledgementRejected);
    if (response.acknowledged_kinetic_sequence < status_.pending_sequence ||
        response.server_kinetic_sequence <
            response.acknowledged_kinetic_sequence) {
        return fail(RecoveryError::SequenceMismatch);
    }
    status_.pending_sequence = response.acknowledged_kinetic_sequence;
    status_.state = RecoveryState::Live;
    status_.last_error = RecoveryError::None;
    ++status_.acknowledgements;
    return {};
}

RecoveryDecision InterpretationRecoveryStateMachine::fail_stream() noexcept {
    if (status_.state == RecoveryState::Closed)
        return {RecoveryAction::Stop, RecoveryError::Closed, 0};
    return fail(RecoveryError::StreamFailed);
}

void InterpretationRecoveryStateMachine::close() noexcept {
    status_.state = RecoveryState::Closed;
}

}  // namespace core::interpretation
