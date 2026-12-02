#include "core/InterpretationReplayValidator.h"

#include <limits>
#include <stdexcept>

namespace core::interpretation {
namespace {

ReplayBatchValidation failure(ReplayBatchError error,
                              ReplayUnavailableReason reason =
                                  ReplayUnavailableReason::None) noexcept {
    ReplayBatchValidation result{};
    result.error = error;
    result.unavailable_reason = reason;
    return result;
}

lob::domain::SourceIdentity source_of(const core::InterpretationEvent& event) noexcept {
    return {event.feed_id, event.channel_id, event.session_id, event.trading_day};
}

}  // namespace

InterpretationReplayValidator::InterpretationReplayValidator()
    : InterpretationReplayValidator(Config{}) {}

InterpretationReplayValidator::InterpretationReplayValidator(Config config)
    : config_(config) {
    if (config_.maximum_frames == 0 ||
        config_.maximum_bytes < ProtocolCodec::frame_header_size) {
        throw std::invalid_argument("invalid replay validation bounds");
    }
}

ReplayBatchValidation InterpretationReplayValidator::validate(
    std::uint64_t request_id,
    std::uint64_t last_applied_sequence,
    const InterpretationControlResponse& response,
    std::span<const std::vector<std::uint8_t>> frames,
    std::optional<lob::domain::SourceIdentity> expected_source) const noexcept {
    if (response.schema_version !=
            InterpretationControlResponse::current_schema_version ||
        response.reserved != 0 ||
        static_cast<std::uint8_t>(response.replay_unavailable_reason) >
            static_cast<std::uint8_t>(ReplayUnavailableReason::InvalidHistory)) {
        return failure(ReplayBatchError::InvalidStatus);
    }
    if (request_id == 0 || response.request_id != request_id)
        return failure(ReplayBatchError::CorrelationMismatch);
    if (response.acknowledged_kinetic_sequence != last_applied_sequence)
        return failure(ReplayBatchError::AcknowledgementMismatch);
    if (response.status == ControlResponseStatus::ReplayUnavailable) {
        if (!frames.empty() || response.replay_first_sequence != 0 ||
            response.replay_last_sequence != 0 ||
            response.replay_frame_count != 0 ||
            response.replay_unavailable_reason == ReplayUnavailableReason::None) {
            return failure(ReplayBatchError::MetadataMismatch);
        }
        return failure(ReplayBatchError::Unavailable,
                       response.replay_unavailable_reason);
    }
    if (response.status != ControlResponseStatus::ReplayAvailable ||
        response.replay_unavailable_reason != ReplayUnavailableReason::None) {
        return failure(ReplayBatchError::InvalidStatus);
    }
    if (response.replay_frame_count != frames.size() ||
        frames.size() > config_.maximum_frames) {
        return failure(ReplayBatchError::FrameCountMismatch);
    }
    if (frames.empty()) {
        if (response.replay_first_sequence != 0 ||
            response.replay_last_sequence != 0 ||
            response.server_kinetic_sequence < last_applied_sequence)
            return failure(ReplayBatchError::MetadataMismatch);
        ReplayBatchValidation result{};
        result.valid = true;
        result.source = expected_source;
        return result;
    }
    if (last_applied_sequence == std::numeric_limits<std::uint64_t>::max() ||
        response.replay_first_sequence != last_applied_sequence + 1 ||
        response.replay_last_sequence < response.replay_first_sequence ||
        response.replay_frame_count !=
            response.replay_last_sequence - response.replay_first_sequence + 1 ||
        response.server_kinetic_sequence < response.replay_last_sequence) {
        return failure(ReplayBatchError::MetadataMismatch);
    }

    std::size_t total_bytes = 0;
    auto batch_source = expected_source;
    std::uint64_t expected_sequence = response.replay_first_sequence;
    for (const auto& frame : frames) {
        if (frame.size() > config_.maximum_bytes - total_bytes)
            return failure(ReplayBatchError::ByteLimitExceeded);
        total_bytes += frame.size();
        const auto decoded = ProtocolCodec::decode_one(frame);
        if (!decoded || decoded.consumed != frame.size())
            return failure(ReplayBatchError::MalformedFrame);
        if (decoded.type != FrameType::Event || !decoded.payload ||
            !std::holds_alternative<core::InterpretationEvent>(*decoded.payload)) {
            return failure(ReplayBatchError::NonEventFrame);
        }
        const auto& event = std::get<core::InterpretationEvent>(*decoded.payload);
        if (event.kinetic_sequence != expected_sequence)
            return failure(ReplayBatchError::SequenceMismatch);
        const auto event_source = source_of(event);
        if (batch_source && *batch_source != event_source)
            return failure(ReplayBatchError::SourceIdentityMismatch);
        if (!batch_source) batch_source = event_source;
        if (expected_sequence != response.replay_last_sequence)
            ++expected_sequence;
    }
    if (expected_sequence != response.replay_last_sequence)
        return failure(ReplayBatchError::SequenceMismatch);

    ReplayBatchValidation result{};
    result.valid = true;
    result.source = batch_source;
    result.first_sequence = response.replay_first_sequence;
    result.last_sequence = response.replay_last_sequence;
    result.frame_count = frames.size();
    result.total_bytes = total_bytes;
    return result;
}

}  // namespace core::interpretation
