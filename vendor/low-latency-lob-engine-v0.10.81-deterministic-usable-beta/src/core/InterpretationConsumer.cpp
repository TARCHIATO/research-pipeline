#include "core/InterpretationConsumer.h"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>

namespace core::interpretation {
namespace {

lob::domain::SourceIdentity source_of(const InterpretationEvent& event) noexcept {
    return {event.feed_id, event.channel_id, event.session_id, event.trading_day};
}

bool authoritative(lob::domain::StateValidity validity) noexcept {
    return validity == lob::domain::StateValidity::Valid ||
           validity == lob::domain::StateValidity::Closed;
}

}  // namespace

InterpretationConsumer::InterpretationConsumer() : InterpretationConsumer(Config{}) {}

InterpretationConsumer::InterpretationConsumer(Config config)
    : config_(config),
      replay_validator_({config.maximum_replay_frames,
                         config.maximum_replay_bytes}) {
    if (config_.maximum_snapshot_instruments == 0 ||
        config_.maximum_snapshot_orders == 0) {
        throw std::invalid_argument("consumer snapshot limits must be non-zero");
    }
    state_ = config_.require_snapshot_before_events
        ? ConsumerState::AwaitingSnapshot
        : ConsumerState::Live;
    status_.state = state_;
}

ConsumeResult InterpretationConsumer::reject(
    ConsumerError error, DecodeError decode_error) noexcept {
    status_.frames_rejected++;
    status_.last_error = error;
    status_.last_decode_error = decode_error;
    if (error != ConsumerError::DuplicateSequence &&
        error != ConsumerError::Closed) {
        if (state_ != ConsumerState::ResyncRequired) {
            status_.resynchronizations++;
        }
        state_ = ConsumerState::ResyncRequired;
    }
    status_.state = state_;
    return {false, 0, error, state_ == ConsumerState::ResyncRequired};
}

ConsumeResult InterpretationConsumer::accept_frame(std::size_t consumed) noexcept {
    status_.frames_accepted++;
    status_.last_error = ConsumerError::None;
    status_.last_decode_error = DecodeError::None;
    status_.state = state_;
    return {true, consumed, ConsumerError::None,
            state_ == ConsumerState::ResyncRequired};
}

ConsumeResult InterpretationConsumer::consume_event(
    const InterpretationEvent& event, std::size_t consumed) noexcept {
    if ((state_ != ConsumerState::Live && state_ != ConsumerState::Replay) ||
        (config_.require_snapshot_before_events && !snapshot_header_)) {
        return reject(ConsumerError::UnexpectedFrame);
    }
    const auto source = source_of(event);
    if (status_.source && *status_.source != source) {
        return reject(ConsumerError::SourceIdentityChanged);
    }
    if (!status_.source) status_.source = source;
    if (event.kinetic_sequence == 0) return reject(ConsumerError::SequenceGap);
    if (has_kinetic_sequence_) {
        if (event.kinetic_sequence <= status_.last_kinetic_sequence) {
            ++status_.frames_rejected;
            ++status_.duplicate_sequences;
            status_.last_error = ConsumerError::DuplicateSequence;
            status_.last_decode_error = DecodeError::None;
            return {false, consumed, ConsumerError::DuplicateSequence, false};
        }
        if (status_.last_kinetic_sequence == std::numeric_limits<std::uint64_t>::max() ||
            event.kinetic_sequence != status_.last_kinetic_sequence + 1) {
            ++status_.sequence_gaps;
            return reject(ConsumerError::SequenceGap);
        }
    }
    status_.last_kinetic_sequence = event.kinetic_sequence;
    has_kinetic_sequence_ = true;
    return accept_frame(consumed);
}

ConsumeResult InterpretationConsumer::consume_snapshot_header(
    const InterpretationSnapshotHeader& header, std::size_t consumed) {
    if (!authoritative(header.validity)) {
        return reject(ConsumerError::SnapshotNotAuthoritative);
    }
    if (header.instrument_count > config_.maximum_snapshot_instruments ||
        header.active_order_count > config_.maximum_snapshot_orders ||
        static_cast<std::uint64_t>(header.instrument_count) >
            std::numeric_limits<std::size_t>::max() ||
        header.active_order_count >
            static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return reject(ConsumerError::SnapshotLimitExceeded);
    }
    if (state_ == ConsumerState::Live && status_.source &&
        *status_.source == header.source && has_kinetic_sequence_ &&
        header.last_kinetic_sequence < status_.last_kinetic_sequence) {
        return reject(ConsumerError::SnapshotSequenceRegression);
    }
    try {
        snapshot_instrument_ids_.clear();
        snapshot_order_ids_.clear();
        snapshot_instrument_ids_.reserve(header.instrument_count);
        snapshot_order_ids_.reserve(static_cast<std::size_t>(header.active_order_count));
    } catch (const std::bad_alloc&) {
        return reject(ConsumerError::SnapshotLimitExceeded);
    } catch (const std::length_error&) {
        return reject(ConsumerError::SnapshotLimitExceeded);
    }
    snapshot_header_ = header;
    snapshot_orders_started_ = false;
    status_.source = header.source;
    state_ = ConsumerState::Snapshot;
    status_.state = state_;
    return accept_frame(consumed);
}

ConsumeResult InterpretationConsumer::consume_snapshot_instrument(
    const InterpretationInstrument& instrument, std::size_t consumed) noexcept {
    if (state_ != ConsumerState::Snapshot || !snapshot_header_ ||
        snapshot_orders_started_ ||
        snapshot_instrument_ids_.size() >= snapshot_header_->instrument_count) {
        return reject(ConsumerError::UnexpectedFrame);
    }
    if (std::find(snapshot_instrument_ids_.begin(),
                  snapshot_instrument_ids_.end(), instrument.instrument_id) !=
        snapshot_instrument_ids_.end()) {
        return reject(ConsumerError::SnapshotDuplicateRecord);
    }
    snapshot_instrument_ids_.push_back(instrument.instrument_id);
    return accept_frame(consumed);
}

ConsumeResult InterpretationConsumer::consume_snapshot_order(
    const InterpretationOrder& order, std::size_t consumed) noexcept {
    if (state_ != ConsumerState::Snapshot || !snapshot_header_ ||
        snapshot_order_ids_.size() >= snapshot_header_->active_order_count) {
        return reject(ConsumerError::UnexpectedFrame);
    }
    snapshot_orders_started_ = true;
    if (std::find(snapshot_order_ids_.begin(), snapshot_order_ids_.end(),
                  order.order_id) != snapshot_order_ids_.end()) {
        return reject(ConsumerError::SnapshotDuplicateRecord);
    }
    snapshot_order_ids_.push_back(order.order_id);
    return accept_frame(consumed);
}

ConsumeResult InterpretationConsumer::consume_snapshot_end(
    std::size_t consumed) noexcept {
    if (state_ != ConsumerState::Snapshot || !snapshot_header_ ||
        snapshot_instrument_ids_.size() != snapshot_header_->instrument_count ||
        snapshot_order_ids_.size() != snapshot_header_->active_order_count) {
        return reject(ConsumerError::SnapshotCountMismatch);
    }
    status_.snapshot_feed_sequence = snapshot_header_->last_feed_sequence.value();
    status_.snapshot_kinetic_sequence = snapshot_header_->last_kinetic_sequence;
    status_.snapshot_instrument_count = snapshot_header_->instrument_count;
    status_.snapshot_order_count = snapshot_header_->active_order_count;
    status_.snapshot_state_digest = snapshot_header_->state_digest;
    status_.last_kinetic_sequence = snapshot_header_->last_kinetic_sequence;
    has_kinetic_sequence_ = true;
    state_ = ConsumerState::Live;
    return accept_frame(consumed);
}

ConsumeResult InterpretationConsumer::consume(
    std::span<const std::uint8_t> bytes) {
    if (state_ == ConsumerState::Closed) return reject(ConsumerError::Closed);
    const auto decoded = ProtocolCodec::decode_one(bytes);
    if (!decoded) return reject(ConsumerError::MalformedFrame, decoded.error);
    ConsumeResult result{};
    switch (decoded.type) {
    case FrameType::Event:
        result = consume_event(std::get<InterpretationEvent>(*decoded.payload),
                               decoded.consumed);
        break;
    case FrameType::SnapshotHeader:
        result = consume_snapshot_header(
            std::get<InterpretationSnapshotHeader>(*decoded.payload),
            decoded.consumed);
        break;
    case FrameType::SnapshotInstrument:
        result = consume_snapshot_instrument(
            std::get<InterpretationInstrument>(*decoded.payload), decoded.consumed);
        break;
    case FrameType::SnapshotOrder:
        result = consume_snapshot_order(
            std::get<InterpretationOrder>(*decoded.payload), decoded.consumed);
        break;
    case FrameType::SnapshotEnd:
        result = consume_snapshot_end(decoded.consumed);
        break;
    default:
        return reject(ConsumerError::MalformedFrame);
    }
    // A syntactically valid frame is consumed even when its semantic state
    // transition is rejected. This prevents a stream transport from retrying
    // the same invalid frame forever; malformed bytes remain unconsumed so the
    // transport can fail closed and disconnect.
    if (result.consumed == 0) result.consumed = decoded.consumed;
    return result;
}

ReplayConsumeResult InterpretationConsumer::apply_replay(
    std::uint64_t request_id,
    const InterpretationControlResponse& response,
    std::span<const std::vector<std::uint8_t>> frames) {
    ReplayConsumeResult result{};
    if (state_ == ConsumerState::Closed) {
        result.error = ConsumerError::Closed;
        result.snapshot_required = true;
        return result;
    }
    if ((state_ != ConsumerState::Live &&
         state_ != ConsumerState::ResyncRequired) ||
        (config_.require_snapshot_before_events && !snapshot_header_)) {
        request_resynchronization();
        status_.last_error = ConsumerError::ReplayNotPermitted;
        status_.last_replay_error = ReplayBatchError::None;
        ++status_.replay_failures;
        result.error = ConsumerError::ReplayNotPermitted;
        result.snapshot_required = true;
        return result;
    }

    const auto validation = replay_validator_.validate(
        request_id, status_.last_kinetic_sequence, response, frames,
        status_.source);
    status_.last_replay_error = validation.error;
    status_.last_replay_unavailable_reason = validation.unavailable_reason;
    result.validation_error = validation.error;
    result.unavailable_reason = validation.unavailable_reason;
    if (!validation) {
        request_resynchronization();
        ++status_.replay_failures;
        result.snapshot_required = true;
        if (validation.error == ReplayBatchError::Unavailable) {
            status_.last_error = ConsumerError::ReplayUnavailable;
            result.error = ConsumerError::ReplayUnavailable;
        } else {
            status_.last_error = ConsumerError::ReplayValidationFailed;
            result.error = ConsumerError::ReplayValidationFailed;
        }
        return result;
    }
    if (frames.empty()) {
        if (state_ == ConsumerState::ResyncRequired) {
            ++status_.replay_failures;
            status_.last_error = ConsumerError::ReplayEmptyRecovery;
            result.error = ConsumerError::ReplayEmptyRecovery;
            result.snapshot_required = true;
            return result;
        }
        ++status_.replays_completed;
        status_.last_error = ConsumerError::None;
        status_.last_replay_error = ReplayBatchError::None;
        result.recovered = true;
        return result;
    }

    state_ = ConsumerState::Replay;
    status_.state = state_;
    for (const auto& frame : frames) {
        const auto consumed = consume(frame);
        if (!consumed.accepted) {
            request_resynchronization();
            ++status_.replay_failures;
            status_.last_error = ConsumerError::ReplayApplicationFailed;
            result.error = ConsumerError::ReplayApplicationFailed;
            result.snapshot_required = true;
            return result;
        }
        ++result.frames_applied;
    }
    state_ = ConsumerState::Live;
    status_.state = state_;
    ++status_.replays_completed;
    status_.replay_frames_applied += result.frames_applied;
    status_.last_error = ConsumerError::None;
    status_.last_replay_error = ReplayBatchError::None;
    status_.last_replay_unavailable_reason = ReplayUnavailableReason::None;
    result.recovered = true;
    return result;
}

void InterpretationConsumer::request_resynchronization() noexcept {
    if (state_ == ConsumerState::Closed) return;
    if (state_ != ConsumerState::ResyncRequired) ++status_.resynchronizations;
    state_ = ConsumerState::ResyncRequired;
    status_.state = state_;
    status_.last_error = ConsumerError::ManualResynchronization;
}

void InterpretationConsumer::close() noexcept {
    state_ = ConsumerState::Closed;
    status_.state = state_;
}

}  // namespace core::interpretation
