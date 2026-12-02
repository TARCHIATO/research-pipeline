#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

#include "core/InterpretationReplayValidator.h"

namespace {

using namespace core;
using namespace core::interpretation;

lob::domain::SourceIdentity source() {
    const auto session = lob::domain::SessionId::from_text("REPLAY0001");
    assert(session);
    return {lob::domain::FeedId{1}, lob::domain::ChannelId{2}, *session,
            lob::domain::TradingDay{20260908}};
}

std::vector<std::uint8_t> frame(std::uint64_t sequence,
                                lob::domain::SourceIdentity identity = source()) {
    InterpretationEvent event{};
    event.kinetic_sequence = sequence;
    event.record_type = static_cast<std::uint8_t>(InterpretationRecordType::Quality);
    event.event_type = 0xff;
    event.flags = static_cast<std::uint32_t>(InterpretationEventFlag::QualityRecord);
    event.commit_succeeded = 1;
    event.feed_id = identity.feed_id;
    event.channel_id = identity.channel_id;
    event.session_id = identity.session_id;
    event.trading_day = identity.trading_day;
    const auto encoded = ProtocolCodec::encode_event(event);
    assert(encoded);
    return *encoded;
}

InterpretationControlResponse available_response() {
    InterpretationControlResponse response{};
    response.request_id = 7;
    response.status = ControlResponseStatus::ReplayAvailable;
    response.server_kinetic_sequence = 12;
    response.acknowledged_kinetic_sequence = 10;
    response.replay_first_sequence = 11;
    response.replay_last_sequence = 12;
    response.replay_frame_count = 2;
    return response;
}

void test_complete_batch() {
    InterpretationReplayValidator validator;
    const std::vector<std::vector<std::uint8_t>> frames{frame(11), frame(12)};
    const auto result = validator.validate(
        7, 10, available_response(), frames, source());
    assert(result);
    assert(result.first_sequence == 11 && result.last_sequence == 12);
    assert(result.frame_count == 2 && result.total_bytes > 0);
    assert(result.source == source());
}

void test_fail_closed_validation() {
    InterpretationReplayValidator validator;
    auto frames = std::vector<std::vector<std::uint8_t>>{frame(11), frame(12)};
    auto response = available_response();

    assert(validator.validate(8, 10, response, frames).error ==
           ReplayBatchError::CorrelationMismatch);
    assert(validator.validate(7, 9, response, frames).error ==
           ReplayBatchError::AcknowledgementMismatch);
    response.replay_frame_count = 1;
    assert(validator.validate(7, 10, response, frames).error ==
           ReplayBatchError::FrameCountMismatch);
    response = available_response();
    response.schema_version = 99;
    assert(validator.validate(7, 10, response, frames).error ==
           ReplayBatchError::InvalidStatus);
    response = available_response();
    frames[1] = frame(13);
    assert(validator.validate(7, 10, response, frames).error ==
           ReplayBatchError::SequenceMismatch);
    auto other = source();
    other.channel_id = lob::domain::ChannelId{3};
    frames[1] = frame(12, other);
    assert(validator.validate(7, 10, response, frames).error ==
           ReplayBatchError::SourceIdentityMismatch);
}

void test_unavailable_and_bounds() {
    InterpretationReplayValidator validator;
    InterpretationControlResponse unavailable{};
    unavailable.request_id = 9;
    unavailable.status = ControlResponseStatus::ReplayUnavailable;
    unavailable.acknowledged_kinetic_sequence = 20;
    unavailable.replay_unavailable_reason = ReplayUnavailableReason::BeforeWindow;
    const std::vector<std::vector<std::uint8_t>> no_frames;
    const auto result = validator.validate(9, 20, unavailable, no_frames);
    assert(!result && result.error == ReplayBatchError::Unavailable);
    assert(result.unavailable_reason == ReplayUnavailableReason::BeforeWindow);

    const auto first = frame(11);
    InterpretationReplayValidator bounded({2, first.size()});
    const std::vector<std::vector<std::uint8_t>> frames{first, frame(12)};
    assert(bounded.validate(7, 10, available_response(), frames).error ==
           ReplayBatchError::ByteLimitExceeded);
}

}  // namespace

int main() {
    test_complete_batch();
    test_fail_closed_validation();
    test_unavailable_and_bounds();
    std::cout << "Interpretation replay validator tests passed\n";
    return 0;
}
