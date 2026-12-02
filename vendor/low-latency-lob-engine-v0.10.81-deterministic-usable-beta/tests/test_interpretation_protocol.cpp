#include <cassert>
#include <cstdint>
#include <iostream>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "core/InterpretationProtocol.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

SourceContext context(std::uint64_t sequence) {
    const auto session = SessionId::from_text("IPCPROTO01");
    assert(session);
    return {{FeedId{7}, ChannelId{8}, *session, TradingDay{20260831}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 100},
            CaptureTimestamp{sequence * 1000}, ReceiveTimestamp{sequence * 2000},
            VenueInstrumentId{99}, VenueTrackingNumber{3}};
}

Price price(std::int64_t mantissa) {
    const auto value = Price::from(mantissa, 4);
    assert(value);
    return *value;
}

InterpretationEvent event() {
    InterpretationEvent output{};
    output.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::NormalizedEvent);
    output.transition_status = static_cast<std::uint8_t>(TransitionStatus::Applied);
    output.validity_before = static_cast<std::uint8_t>(StateValidity::Valid);
    output.validity_after = static_cast<std::uint8_t>(StateValidity::Valid);
    output.validity = output.validity_after;
    output.commit_succeeded = 1;
    output.kinetic_sequence = 42;
    output.journal_sequence = 77;
    output.producer_timestamp_ns = 1234;
    output.feed_id = FeedId{7};
    output.channel_id = ChannelId{8};
    output.session_id = context(10).source.session_id;
    output.trading_day = TradingDay{20260831};
    output.feed_sequence = 10;
    output.exchange_timestamp = 1000;
    output.capture_timestamp = 10'000;
    output.receive_timestamp = 20'000;
    output.instrument_id = 12;
    output.venue_instrument_id = 99;
    output.order_id = 9001;
    output.price_ticks = 125'000;
    output.price_scale = 4;
    output.quantity = 250;
    output.quantity_delta = 250;
    output.event_type = static_cast<std::uint8_t>(EventKind::AddOrder);
    output.side = 1;
    output.validity = static_cast<std::uint8_t>(StateValidity::Valid);
    output.flags = static_cast<std::uint32_t>(InterpretationEventFlag::HasInstrument) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasVenueInstrument) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasOrder) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasPrice) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasPriceScale) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasQuantity) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasQuantityDelta) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasCaptureTimestamp) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasReceiveTimestamp) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasJournalSequence) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasNormalizedEvent) |
                   static_cast<std::uint32_t>(InterpretationEventFlag::HasTransitionResult);
    output.normalized_event = {context(10), AddOrderEvent{
        InstrumentId{12}, OrderId{9001}, Side::Buy, Quantity{250}, price(125'000),
        ParticipantCode::from("MM01")}};
    return output;
}

void test_event_round_trip_is_canonical() {
    const auto encoded = ProtocolCodec::encode_event(event());
    assert(encoded && encoded->size() > ProtocolCodec::frame_header_size);
    const auto decoded = ProtocolCodec::decode_one(*encoded);
    assert(decoded && decoded.type == FrameType::Event);
    const auto& value = std::get<InterpretationEvent>(*decoded.payload);
    assert(value.kinetic_sequence == 42 && value.journal_sequence == 77);
    assert(value.normalized_event.kind() == EventKind::AddOrder);
    assert(value.normalized_event.context == event().normalized_event.context);
    assert(decoded.consumed == encoded->size());
    const auto reencoded = ProtocolCodec::encode_event(value);
    assert(reencoded && *reencoded == *encoded);
}

void test_quality_control_and_snapshot_frames() {
    auto quality = event();
    quality.record_type = static_cast<std::uint8_t>(InterpretationRecordType::Quality);
    quality.event_type = 0xff;
    quality.flags &= ~static_cast<std::uint32_t>(InterpretationEventFlag::HasNormalizedEvent);
    quality.flags |= static_cast<std::uint32_t>(InterpretationEventFlag::QualityRecord);
    quality.normalized_event = {};
    const auto quality_bytes = ProtocolCodec::encode_event(quality);
    assert(quality_bytes && ProtocolCodec::decode_one(*quality_bytes));

    InterpretationSnapshotHeader header{};
    header.source = context(10).source;
    header.last_feed_sequence = FeedSequence{10};
    header.last_kinetic_sequence = 42;
    header.validity = StateValidity::Valid;
    header.state_digest.bytes[0] = 0xab;
    header.instrument_count = 1;
    header.active_order_count = 1;
    const auto instrument = InterpretationInstrument{12, 99, 4, 100,
        {'A', 'B', 'C'}, 'T', 125'000, 500};
    const auto order = InterpretationOrder{12, 99, 9001, 125'000, 250, 0, 1,
        {'M', 'M', '0', '1'}};
    const auto header_bytes = ProtocolCodec::encode_snapshot_header(header);
    const auto instrument_bytes = ProtocolCodec::encode_snapshot_instrument(instrument);
    const auto order_bytes = ProtocolCodec::encode_snapshot_order(order);
    const auto end_bytes = ProtocolCodec::encode_snapshot_end();
    assert(header_bytes && instrument_bytes && order_bytes && !end_bytes.empty());
    assert(std::get<InterpretationSnapshotHeader>(
        *ProtocolCodec::decode_one(*header_bytes).payload).last_kinetic_sequence == 42);
    assert(std::get<InterpretationInstrument>(
        *ProtocolCodec::decode_one(*instrument_bytes).payload).instrument_id == 12);
    assert(std::get<InterpretationOrder>(
        *ProtocolCodec::decode_one(*order_bytes).payload).order_id == 9001);
    assert(std::holds_alternative<std::monostate>(
        *ProtocolCodec::decode_one(end_bytes).payload));
}

void test_stream_walk_and_fail_closed_prefixes() {
    const auto encoded = *ProtocolCodec::encode_event(event());
    std::vector<std::uint8_t> stream = encoded;
    const auto end = ProtocolCodec::encode_snapshot_end();
    stream.insert(stream.end(), end.begin(), end.end());
    const auto first = ProtocolCodec::decode_one(stream);
    assert(first && first.consumed == encoded.size());
    const auto second = ProtocolCodec::decode_one(
        std::span<const std::uint8_t>{stream}.subspan(first.consumed));
    assert(second && second.consumed == end.size());
    for (std::size_t size = 0; size < encoded.size(); ++size) {
        const auto result = ProtocolCodec::decode_one(
            std::span<const std::uint8_t>{encoded.data(), size});
        assert(!result && result.error == DecodeError::Truncated);
    }
    auto bad_magic = encoded;
    bad_magic[0] ^= 0xff;
    assert(ProtocolCodec::decode_one(bad_magic).error == DecodeError::InvalidMagic);
    auto bad_reserved = encoded;
    bad_reserved[11] = 1;
    assert(ProtocolCodec::decode_one(bad_reserved).error == DecodeError::InvalidFrame);
    auto bad_version = encoded;
    bad_version[8] = 2;
    assert(ProtocolCodec::decode_one(bad_version).error == DecodeError::UnsupportedVersion);
}

void test_invalid_in_process_layout_never_crosses_wire_boundary() {
    auto invalid = event();
    invalid.flags |= (1u << 31);
    assert(!ProtocolCodec::encode_event(invalid));
    invalid = event();
    invalid.normalized_event.context.feed_sequence = FeedSequence{11};
    assert(!ProtocolCodec::encode_event(invalid));
    auto invalid_order = InterpretationOrder{1, 1, 1, 100, 5, 0, 3, {}};
    assert(!ProtocolCodec::encode_snapshot_order(invalid_order));
}

void test_control_frames_are_versioned_and_bounded() {
    InterpretationControlRequest request{};
    request.request_id = 17;
    request.kind = ControlRequestKind::RequestReplay;
    request.last_kinetic_sequence = 123;
    const auto request_bytes = ProtocolCodec::encode_control_request(request);
    assert(request_bytes);
    const auto decoded_request = ProtocolCodec::decode_one(*request_bytes);
    assert(decoded_request && decoded_request.type == FrameType::ControlRequest);
    const auto& request_value =
        std::get<InterpretationControlRequest>(*decoded_request.payload);
    assert(request_value.request_id == 17 &&
           request_value.kind == ControlRequestKind::RequestReplay &&
           request_value.last_kinetic_sequence == 123);
    assert(ProtocolCodec::encode_control_request(request_value) == request_bytes);

    InterpretationControlResponse response{};
    response.request_id = request.request_id;
    response.status = ControlResponseStatus::ReplayAvailable;
    response.server_kinetic_sequence = 200;
    response.acknowledged_kinetic_sequence = 123;
    response.replay_first_sequence = 124;
    response.replay_last_sequence = 200;
    response.replay_frame_count = 77;
    const auto response_bytes = ProtocolCodec::encode_control_response(response);
    assert(response_bytes);
    const auto decoded_response = ProtocolCodec::decode_one(*response_bytes);
    assert(decoded_response && decoded_response.type == FrameType::ControlResponse);
    const auto& response_value =
        std::get<InterpretationControlResponse>(*decoded_response.payload);
    assert(response_value.request_id == 17 &&
           response_value.status == ControlResponseStatus::ReplayAvailable &&
           !response_value.resync_required &&
           response_value.server_kinetic_sequence == 200 &&
           response_value.acknowledged_kinetic_sequence == 123 &&
           response_value.replay_first_sequence == 124 &&
           response_value.replay_last_sequence == 200 &&
           response_value.replay_frame_count == 77);

    InterpretationControlResponse unavailable{};
    unavailable.request_id = 18;
    unavailable.status = ControlResponseStatus::ReplayUnavailable;
    unavailable.replay_unavailable_reason = ReplayUnavailableReason::BeforeWindow;
    const auto unavailable_bytes = ProtocolCodec::encode_control_response(unavailable);
    assert(unavailable_bytes);
    const auto unavailable_decoded = ProtocolCodec::decode_one(*unavailable_bytes);
    assert(unavailable_decoded);
    assert(std::get<InterpretationControlResponse>(
               *unavailable_decoded.payload).replay_unavailable_reason ==
           ReplayUnavailableReason::BeforeWindow);

    auto invalid_request = request;
    invalid_request.request_id = 0;
    assert(!ProtocolCodec::encode_control_request(invalid_request));
    invalid_request = request;
    invalid_request.reserved = 1;
    assert(!ProtocolCodec::encode_control_request(invalid_request));
    auto invalid_response = response;
    invalid_response.status = static_cast<ControlResponseStatus>(0xff);
    assert(!ProtocolCodec::encode_control_response(invalid_response));
    invalid_response = unavailable;
    invalid_response.replay_unavailable_reason = ReplayUnavailableReason::None;
    assert(!ProtocolCodec::encode_control_response(invalid_response));

    auto malformed = *request_bytes;
    malformed[16 + 13] = 1;  // reserved u16 in the request body
    assert(ProtocolCodec::decode_one(malformed).error ==
           DecodeError::InvalidFrame);
    for (std::size_t size = 0; size < response_bytes->size(); ++size) {
        const auto result = ProtocolCodec::decode_one(
            std::span<const std::uint8_t>{response_bytes->data(), size});
        assert(!result && result.error == DecodeError::Truncated);
    }
}

}  // namespace

int main() {
    test_event_round_trip_is_canonical();
    test_quality_control_and_snapshot_frames();
    test_stream_walk_and_fail_closed_prefixes();
    test_invalid_in_process_layout_never_crosses_wire_boundary();
    test_control_frames_are_versioned_and_bounded();
    std::cout << "Interpretation protocol tests passed\n";
    return 0;
}
