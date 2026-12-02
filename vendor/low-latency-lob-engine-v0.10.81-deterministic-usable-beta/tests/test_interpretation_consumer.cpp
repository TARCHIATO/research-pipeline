#include <cassert>
#include <cstdint>
#include <iostream>
#include <span>
#include <vector>

#include "core/InterpretationConsumer.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

SourceIdentity source() {
    const auto session = SessionId::from_text("CONSUMER01");
    assert(session);
    return {FeedId{1}, ChannelId{2}, *session, TradingDay{20260831}};
}

InterpretationEvent live_event(std::uint64_t sequence) {
    InterpretationEvent event{};
    event.record_type = static_cast<std::uint8_t>(InterpretationRecordType::Control);
    event.control_kind = static_cast<std::uint8_t>(InterpretationControlKind::GapRecovered);
    event.event_type = 0xfe;
    event.flags = static_cast<std::uint32_t>(InterpretationEventFlag::ControlRecord);
    event.feed_id = source().feed_id;
    event.channel_id = source().channel_id;
    event.session_id = source().session_id;
    event.trading_day = source().trading_day;
    event.feed_sequence = sequence;
    event.kinetic_sequence = sequence;
    event.validity_before = static_cast<std::uint8_t>(StateValidity::Valid);
    event.validity_after = event.validity_before;
    event.validity = event.validity_after;
    return event;
}

InterpretationSnapshotHeader snapshot_header(std::uint64_t kinetic) {
    InterpretationSnapshotHeader header{};
    header.source = source();
    header.last_feed_sequence = FeedSequence{50};
    header.last_kinetic_sequence = kinetic;
    header.validity = StateValidity::Valid;
    header.instrument_count = 1;
    header.active_order_count = 1;
    header.state_digest.bytes[0] = 0x44;
    return header;
}

std::vector<std::uint8_t> encoded_event(std::uint64_t sequence) {
    const auto encoded = ProtocolCodec::encode_event(live_event(sequence));
    assert(encoded);
    return *encoded;
}

void test_snapshot_gate_and_exact_resume() {
    InterpretationConsumer consumer;
    assert(consumer.state() == ConsumerState::AwaitingSnapshot);
    const auto header = snapshot_header(10);
    const auto header_bytes = ProtocolCodec::encode_snapshot_header(header);
    const auto instrument_bytes = ProtocolCodec::encode_snapshot_instrument(
        InterpretationInstrument{7, 77, 4, 100, {'T', 'E', 'S', 'T'}, 'T', 0, 0});
    const auto order_bytes = ProtocolCodec::encode_snapshot_order(
        InterpretationOrder{7, 77, 9001, 12500, 100, 0, 1, {}});
    const auto end_bytes = ProtocolCodec::encode_snapshot_end();
    assert(header_bytes && instrument_bytes && order_bytes);
    assert(consumer.consume(*header_bytes).accepted);
    assert(consumer.consume(*instrument_bytes).accepted);
    assert(consumer.consume(*order_bytes).accepted);
    assert(consumer.consume(end_bytes).accepted);
    assert(consumer.state() == ConsumerState::Live);
    assert(consumer.status().last_kinetic_sequence == 10);
    assert(consumer.consume(encoded_event(11)).accepted);
    assert(consumer.status().snapshot_feed_sequence == 50);
}

void test_gap_duplicate_source_and_resync() {
    InterpretationConsumer::Config config;
    config.require_snapshot_before_events = false;
    InterpretationConsumer consumer(config);
    assert(consumer.consume(encoded_event(1)).accepted);
    auto duplicate = consumer.consume(encoded_event(1));
    assert(!duplicate.accepted && duplicate.error == ConsumerError::DuplicateSequence);
    auto gap = consumer.consume(encoded_event(3));
    assert(!gap.accepted && gap.error == ConsumerError::SequenceGap &&
           gap.resync_required);
    assert(consumer.state() == ConsumerState::ResyncRequired);
    assert(!consumer.consume(encoded_event(4)).accepted);

    auto replacement = snapshot_header(4);
    replacement.source.channel_id = ChannelId{9};
    const auto replacement_bytes = ProtocolCodec::encode_snapshot_header(replacement);
    assert(replacement_bytes);
    assert(consumer.consume(*replacement_bytes).accepted);
    const auto instrument_bytes = ProtocolCodec::encode_snapshot_instrument(
        InterpretationInstrument{7, 77, 4, 100, {'T'}, 'T', 0, 0});
    const auto order_bytes = ProtocolCodec::encode_snapshot_order(
        InterpretationOrder{7, 77, 9002, 12500, 100, 0, 1, {}});
    assert(instrument_bytes && order_bytes);
    assert(consumer.consume(*instrument_bytes).accepted);
    assert(consumer.consume(*order_bytes).accepted);
    assert(consumer.consume(ProtocolCodec::encode_snapshot_end()).accepted);
    auto wrong_source = live_event(5);
    wrong_source.channel_id = ChannelId{10};
    wrong_source.kinetic_sequence = 5;
    wrong_source.feed_sequence = 51;
    assert(consumer.consume(*ProtocolCodec::encode_event(wrong_source)).error ==
           ConsumerError::SourceIdentityChanged);
}

void test_snapshot_counts_and_protocol_errors_fail_closed() {
    InterpretationConsumer consumer;
    auto header = snapshot_header(1);
    header.instrument_count = 0;
    header.active_order_count = 0;
    const auto header_bytes = ProtocolCodec::encode_snapshot_header(header);
    assert(header_bytes && consumer.consume(*header_bytes).accepted);
    const auto end = consumer.consume(ProtocolCodec::encode_snapshot_end());
    assert(end.accepted && consumer.state() == ConsumerState::Live);

    InterpretationConsumer::Config bounded_config;
    bounded_config.maximum_snapshot_instruments = 1;
    bounded_config.maximum_snapshot_orders = 1;
    InterpretationConsumer bounded{bounded_config};
    auto too_many = snapshot_header(1);
    too_many.instrument_count = 2;
    const auto too_many_bytes = ProtocolCodec::encode_snapshot_header(too_many);
    assert(too_many_bytes);
    assert(bounded.consume(*too_many_bytes).error == ConsumerError::SnapshotLimitExceeded);
    assert(bounded.state() == ConsumerState::ResyncRequired);

    InterpretationConsumer closed;
    closed.close();
    const auto result = closed.consume(encoded_event(1));
    assert(!result.accepted && result.error == ConsumerError::Closed);
}

void establish_snapshot(InterpretationConsumer& consumer,
                        std::uint64_t sequence) {
    const auto header_bytes =
        ProtocolCodec::encode_snapshot_header(snapshot_header(sequence));
    const auto instrument_bytes = ProtocolCodec::encode_snapshot_instrument(
        InterpretationInstrument{7, 77, 4, 100, {'T'}, 'T', 0, 0});
    const auto order_bytes = ProtocolCodec::encode_snapshot_order(
        InterpretationOrder{7, 77, 9003, 12500, 100, 0, 1, {}});
    assert(header_bytes && instrument_bytes && order_bytes);
    assert(consumer.consume(*header_bytes).accepted);
    assert(consumer.consume(*instrument_bytes).accepted);
    assert(consumer.consume(*order_bytes).accepted);
    assert(consumer.consume(ProtocolCodec::encode_snapshot_end()).accepted);
}

InterpretationControlResponse replay_response(
    std::uint64_t request_id, std::uint64_t base,
    std::uint64_t first, std::uint64_t last) {
    InterpretationControlResponse response{};
    response.request_id = request_id;
    response.status = ControlResponseStatus::ReplayAvailable;
    response.server_kinetic_sequence = last;
    response.acknowledged_kinetic_sequence = base;
    response.replay_first_sequence = first;
    response.replay_last_sequence = last;
    response.replay_frame_count = last - first + 1;
    return response;
}

void test_transactional_replay_recovery() {
    InterpretationConsumer consumer;
    establish_snapshot(consumer, 10);
    assert(consumer.consume(encoded_event(11)).accepted);
    const auto gap = consumer.consume(encoded_event(13));
    assert(!gap.accepted && gap.error == ConsumerError::SequenceGap);
    assert(consumer.state() == ConsumerState::ResyncRequired);
    assert(consumer.status().last_kinetic_sequence == 11);

    const std::vector<std::vector<std::uint8_t>> replay_frames{
        encoded_event(12), encoded_event(13)};
    const auto recovered = consumer.apply_replay(
        44, replay_response(44, 11, 12, 13), replay_frames);
    assert(recovered.recovered && recovered.frames_applied == 2);
    assert(!recovered.snapshot_required);
    assert(consumer.state() == ConsumerState::Live);
    assert(consumer.status().last_kinetic_sequence == 13);
    assert(consumer.status().replays_completed == 1);
    assert(consumer.status().replay_frames_applied == 2);
    assert(consumer.consume(encoded_event(14)).accepted);

    consumer.request_resynchronization();
    InterpretationControlResponse unavailable{};
    unavailable.request_id = 45;
    unavailable.status = ControlResponseStatus::ReplayUnavailable;
    unavailable.acknowledged_kinetic_sequence = 14;
    unavailable.replay_unavailable_reason = ReplayUnavailableReason::BeforeWindow;
    const std::vector<std::vector<std::uint8_t>> empty;
    const auto fallback = consumer.apply_replay(45, unavailable, empty);
    assert(!fallback.recovered && fallback.snapshot_required);
    assert(fallback.error == ConsumerError::ReplayUnavailable);
    assert(fallback.unavailable_reason == ReplayUnavailableReason::BeforeWindow);
}

void test_replay_prevalidation_prevents_partial_application() {
    InterpretationConsumer::Config config;
    config.require_snapshot_before_events = false;
    InterpretationConsumer consumer(config);
    assert(consumer.consume(encoded_event(1)).accepted);
    consumer.request_resynchronization();
    auto wrong_source = live_event(2);
    wrong_source.channel_id = ChannelId{9};
    const auto wrong_frame = ProtocolCodec::encode_event(wrong_source);
    assert(wrong_frame);
    const std::vector<std::vector<std::uint8_t>> frames{*wrong_frame};
    const auto rejected = consumer.apply_replay(
        50, replay_response(50, 1, 2, 2), frames);
    assert(!rejected.recovered && rejected.frames_applied == 0);
    assert(rejected.error == ConsumerError::ReplayValidationFailed);
    assert(rejected.validation_error == ReplayBatchError::SourceIdentityMismatch);
    assert(consumer.status().last_kinetic_sequence == 1);

    InterpretationConsumer awaiting_snapshot;
    const auto not_permitted = awaiting_snapshot.apply_replay(
        51, replay_response(51, 0, 1, 1),
        std::vector<std::vector<std::uint8_t>>{encoded_event(1)});
    assert(not_permitted.error == ConsumerError::ReplayNotPermitted);
    assert(not_permitted.snapshot_required);
}

}  // namespace

int main() {
    test_snapshot_gate_and_exact_resume();
    test_gap_duplicate_source_and_resync();
    test_snapshot_counts_and_protocol_errors_fail_closed();
    test_transactional_replay_recovery();
    test_replay_prevalidation_prevents_partial_application();
    std::cout << "Interpretation consumer tests passed\n";
    return 0;
}
