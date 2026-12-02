#include "core/InterpretationDelivery.h"

namespace core::interpretation {

InterpretationDeliveryCoordinator::InterpretationDeliveryCoordinator(
    InterpretationDeliverySink* sink) noexcept
    : sink_(sink) {}

bool InterpretationDeliveryCoordinator::deliver_stream(
    FrameType type, const FramePayload& payload) noexcept {
    if (status_.state == DeliveryState::Closed) {
        status_.last_error = DeliveryError::Closed;
        return false;
    }
    if (status_.state == DeliveryState::Failed) return false;

    switch (type) {
    case FrameType::Event: {
        const auto* event = std::get_if<InterpretationEvent>(&payload);
        if (event == nullptr) return fail(DeliveryError::InvalidPayload);
        if (status_.state != DeliveryState::Idle) {
            return fail(DeliveryError::InvalidTransition);
        }
        if (sink_ != nullptr && !sink_->live_event(*event)) {
            return fail(DeliveryError::SinkRejected);
        }
        ++status_.live_events;
        status_.last_error = DeliveryError::None;
        return true;
    }
    case FrameType::SnapshotHeader: {
        const auto* header =
            std::get_if<InterpretationSnapshotHeader>(&payload);
        if (header == nullptr) return fail(DeliveryError::InvalidPayload);
        if (status_.state != DeliveryState::Idle) {
            return fail(DeliveryError::InvalidTransition);
        }
        status_.state = DeliveryState::Snapshot;
        ++status_.snapshot_transactions;
        if (sink_ != nullptr && !sink_->begin_snapshot(*header)) {
            return fail(DeliveryError::SinkRejected);
        }
        status_.last_error = DeliveryError::None;
        return true;
    }
    case FrameType::SnapshotInstrument: {
        const auto* instrument =
            std::get_if<InterpretationInstrument>(&payload);
        if (instrument == nullptr) return fail(DeliveryError::InvalidPayload);
        if (status_.state != DeliveryState::Snapshot) {
            return fail(DeliveryError::InvalidTransition);
        }
        if (sink_ != nullptr && !sink_->snapshot_instrument(*instrument)) {
            return fail(DeliveryError::SinkRejected);
        }
        ++status_.snapshot_records;
        status_.last_error = DeliveryError::None;
        return true;
    }
    case FrameType::SnapshotOrder: {
        const auto* order = std::get_if<InterpretationOrder>(&payload);
        if (order == nullptr) return fail(DeliveryError::InvalidPayload);
        if (status_.state != DeliveryState::Snapshot) {
            return fail(DeliveryError::InvalidTransition);
        }
        if (sink_ != nullptr && !sink_->snapshot_order(*order)) {
            return fail(DeliveryError::SinkRejected);
        }
        ++status_.snapshot_records;
        status_.last_error = DeliveryError::None;
        return true;
    }
    case FrameType::SnapshotEnd:
        if (!std::holds_alternative<std::monostate>(payload)) {
            return fail(DeliveryError::InvalidPayload);
        }
        if (status_.state != DeliveryState::Snapshot) {
            return fail(DeliveryError::InvalidTransition);
        }
        if (sink_ != nullptr && !sink_->commit_snapshot()) {
            return fail(DeliveryError::SinkRejected);
        }
        status_.state = DeliveryState::Idle;
        status_.last_error = DeliveryError::None;
        ++status_.snapshot_commits;
        return true;
    default:
        return fail(DeliveryError::InvalidTransition);
    }
}

bool InterpretationDeliveryCoordinator::begin_replay(
    const InterpretationControlResponse& response) noexcept {
    if (status_.state == DeliveryState::Closed) {
        status_.last_error = DeliveryError::Closed;
        return false;
    }
    if (status_.state != DeliveryState::Idle ||
        response.status != ControlResponseStatus::ReplayAvailable) {
        return fail(DeliveryError::InvalidTransition);
    }
    status_.state = DeliveryState::Replay;
    ++status_.replay_transactions;
    if (sink_ != nullptr && !sink_->begin_replay(response)) {
        return fail(DeliveryError::SinkRejected);
    }
    status_.last_error = DeliveryError::None;
    return true;
}

bool InterpretationDeliveryCoordinator::replay_event(
    const InterpretationEvent& event) noexcept {
    if (status_.state == DeliveryState::Closed) {
        status_.last_error = DeliveryError::Closed;
        return false;
    }
    if (status_.state != DeliveryState::Replay) {
        return fail(DeliveryError::InvalidTransition);
    }
    if (sink_ != nullptr && !sink_->replay_event(event)) {
        return fail(DeliveryError::SinkRejected);
    }
    ++status_.replay_events;
    status_.last_error = DeliveryError::None;
    return true;
}

bool InterpretationDeliveryCoordinator::commit_replay() noexcept {
    if (status_.state == DeliveryState::Closed) {
        status_.last_error = DeliveryError::Closed;
        return false;
    }
    if (status_.state != DeliveryState::Replay) {
        return fail(DeliveryError::InvalidTransition);
    }
    if (sink_ != nullptr && !sink_->commit_replay()) {
        return fail(DeliveryError::SinkRejected);
    }
    status_.state = DeliveryState::Idle;
    status_.last_error = DeliveryError::None;
    ++status_.replay_commits;
    return true;
}

void InterpretationDeliveryCoordinator::fail_generation() noexcept {
    if (status_.state == DeliveryState::Closed ||
        status_.state == DeliveryState::Failed) return;
    (void)fail(DeliveryError::UpstreamRejected);
}

void InterpretationDeliveryCoordinator::abort_active() noexcept {
    if (status_.state == DeliveryState::Snapshot) {
        if (sink_ != nullptr) sink_->abort_snapshot();
        ++status_.snapshot_aborts;
    } else if (status_.state == DeliveryState::Replay) {
        if (sink_ != nullptr) sink_->abort_replay();
        ++status_.replay_aborts;
    }
}

bool InterpretationDeliveryCoordinator::fail(DeliveryError error) noexcept {
    abort_active();
    status_.state = DeliveryState::Failed;
    status_.last_error = error;
    ++status_.failures;
    return false;
}

void InterpretationDeliveryCoordinator::reset() noexcept {
    if (status_.state == DeliveryState::Closed) return;
    abort_active();
    status_.state = DeliveryState::Idle;
    status_.last_error = DeliveryError::None;
}

void InterpretationDeliveryCoordinator::close() noexcept {
    if (status_.state == DeliveryState::Closed) return;
    abort_active();
    if (sink_ != nullptr) sink_->close();
    status_.state = DeliveryState::Closed;
    status_.last_error = DeliveryError::None;
}

}  // namespace core::interpretation
