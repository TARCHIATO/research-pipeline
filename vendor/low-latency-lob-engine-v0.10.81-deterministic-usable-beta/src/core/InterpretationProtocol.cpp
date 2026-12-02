#include "core/InterpretationProtocol.h"

#include <algorithm>
#include <utility>

#include "core/JournalEventCodec.h"
#include "core/PortableBinary.h"
#include "lob/domain/MarketTypes.h"

namespace core::interpretation {
namespace {

using core::portable::BinaryReader;
using core::portable::BinaryWriter;
using lob::domain::StateValidity;

constexpr std::uint32_t flag(InterpretationEventFlag value) noexcept {
    return static_cast<std::uint32_t>(value);
}

constexpr std::uint32_t known_flags =
    flag(InterpretationEventFlag::HasInstrument) |
    flag(InterpretationEventFlag::HasVenueInstrument) |
    flag(InterpretationEventFlag::HasOrder) |
    flag(InterpretationEventFlag::HasSecondary) |
    flag(InterpretationEventFlag::HasPrice) |
    flag(InterpretationEventFlag::HasQuantity) |
    flag(InterpretationEventFlag::HasQuantityDelta) |
    flag(InterpretationEventFlag::HasCaptureTimestamp) |
    flag(InterpretationEventFlag::HasReceiveTimestamp) |
    flag(InterpretationEventFlag::Recovered) |
    flag(InterpretationEventFlag::PriceFromRestingOrder) |
    flag(InterpretationEventFlag::HasJournalSequence) |
    flag(InterpretationEventFlag::HasNormalizedEvent) |
    flag(InterpretationEventFlag::HasTransitionResult) |
    flag(InterpretationEventFlag::QualityRecord) |
    flag(InterpretationEventFlag::ControlRecord) |
    flag(InterpretationEventFlag::HasPriceScale) |
    flag(InterpretationEventFlag::ResyncRequired);

bool valid_enum(std::uint8_t value, std::uint8_t maximum) noexcept {
    return value <= maximum;
}

bool valid_event_shape(const InterpretationEvent& event) noexcept {
    if (event.schema_version != InterpretationSnapshotHeader::current_schema_version ||
        (event.flags & ~known_flags) != 0 || event.reserved != 0 ||
        event.commit_succeeded > 1 ||
        !valid_enum(event.record_type, static_cast<std::uint8_t>(
            InterpretationRecordType::Control)) ||
        !valid_enum(event.transition_status, static_cast<std::uint8_t>(
            lob::domain::TransitionStatus::CapacityExhausted)) ||
        !valid_enum(event.validity_before, static_cast<std::uint8_t>(
            StateValidity::Closed)) ||
        !valid_enum(event.validity_after, static_cast<std::uint8_t>(
            StateValidity::Closed)) ||
        !valid_enum(event.validity, static_cast<std::uint8_t>(
            StateValidity::Closed)) ||
        event.validity != event.validity_after ||
        (((event.flags & flag(InterpretationEventFlag::HasPrice)) == 0 &&
          event.price_scale != 0) ||
         ((event.flags & flag(InterpretationEventFlag::HasPrice)) != 0 &&
          event.price_scale > lob::domain::Price::maximum_scale))) {
        return false;
    }

    const auto event_type = static_cast<InterpretationRecordType>(
        event.record_type);
    const bool has_normalized =
        (event.flags & flag(InterpretationEventFlag::HasNormalizedEvent)) != 0;
    const bool quality =
        (event.flags & flag(InterpretationEventFlag::QualityRecord)) != 0;
    const bool control =
        (event.flags & flag(InterpretationEventFlag::ControlRecord)) != 0;
    if ((event_type == InterpretationRecordType::NormalizedEvent) !=
            has_normalized ||
        (event_type == InterpretationRecordType::Quality) != quality ||
        (event_type == InterpretationRecordType::Control) != control ||
        (has_normalized && (quality || control)) ||
        ((event.flags & flag(InterpretationEventFlag::HasPrice)) != 0 &&
         (event.flags & flag(InterpretationEventFlag::HasPriceScale)) == 0) ||
        ((event.flags & flag(InterpretationEventFlag::HasPrice)) == 0 &&
         (event.flags & flag(InterpretationEventFlag::HasPriceScale)) != 0) ||
        !valid_enum(event.side, 2)) {
        return false;
    }
    if (quality && event.event_type != 0xff) return false;
    if (control && event.event_type != 0xfe && event.event_type != 0xfd)
        return false;
    if (event.control_kind > static_cast<std::uint8_t>(
            InterpretationControlKind::SnapshotReady)) {
        return false;
    }
    return true;
}

std::optional<std::vector<std::uint8_t>> frame(
    FrameType type, const std::vector<std::uint8_t>& body) {
    if (body.size() > ProtocolCodec::maximum_frame_size -
                     ProtocolCodec::frame_header_size) {
        return std::nullopt;
    }
    BinaryWriter writer(ProtocolCodec::frame_header_size + body.size());
    writer.raw(ProtocolCodec::magic);
    writer.u16(ProtocolCodec::protocol_version);
    writer.u8(static_cast<std::uint8_t>(type));
    writer.u8(0);  // header flags are reserved and must remain zero
    writer.u32(static_cast<std::uint32_t>(
        ProtocolCodec::frame_header_size + body.size()));
    writer.raw(body);
    return writer.take();
}

void write_event_body(const InterpretationEvent& event, BinaryWriter& writer,
                      std::span<const std::uint8_t> normalized_bytes) {
    writer.u32(event.schema_version);
    writer.u64(event.kinetic_sequence);
    writer.u64(event.journal_sequence);
    writer.u64(event.producer_timestamp_ns);
    writer.u8(event.record_type);
    writer.u8(event.transition_status);
    writer.u16(event.error_code);
    writer.u8(event.validity_before);
    writer.u8(event.validity_after);
    writer.boolean(event.commit_succeeded != 0);
    writer.u8(event.control_kind);
    writer.u16(event.reserved);
    writer.source_identity({event.feed_id, event.channel_id, event.session_id,
                            event.trading_day});
    writer.u64(event.feed_sequence);
    writer.u64(event.exchange_timestamp);
    writer.boolean((event.flags & flag(
        InterpretationEventFlag::HasCaptureTimestamp)) != 0);
    if ((event.flags & flag(InterpretationEventFlag::HasCaptureTimestamp)) != 0)
        writer.u64(event.capture_timestamp);
    writer.boolean((event.flags & flag(
        InterpretationEventFlag::HasReceiveTimestamp)) != 0);
    if ((event.flags & flag(InterpretationEventFlag::HasReceiveTimestamp)) != 0)
        writer.u64(event.receive_timestamp);
    writer.u32(event.instrument_id);
    writer.u32(event.venue_instrument_id);
    writer.u64(event.order_id);
    writer.u64(event.secondary_id);
    writer.i64(event.price_ticks);
    writer.u8(event.price_scale);
    writer.u64(event.quantity);
    writer.i64(event.quantity_delta);
    writer.u8(event.event_type);
    writer.u8(event.side);
    writer.u8(event.validity);
    writer.u32(event.flags);
    writer.boolean(!normalized_bytes.empty());
    if (!normalized_bytes.empty()) {
        writer.u32(static_cast<std::uint32_t>(normalized_bytes.size()));
        writer.raw(normalized_bytes);
    }
}

std::optional<std::vector<std::uint8_t>> encode_event_body(
    const InterpretationEvent& event) {
    if (!valid_event_shape(event)) return std::nullopt;
    std::vector<std::uint8_t> normalized;
    if ((event.flags & flag(InterpretationEventFlag::HasNormalizedEvent)) != 0) {
        BinaryWriter normalized_writer;
        if (journal::JournalEventCodec::encode(event.normalized_event,
                                               normalized_writer) &&
            event.event_type == static_cast<std::uint8_t>(
                event.normalized_event.kind())) {
            const auto& context = event.normalized_event.context;
            if (context.source.feed_id.value() == event.feed_id.value() &&
                context.source.channel_id.value() == event.channel_id.value() &&
                context.source.session_id == event.session_id &&
                context.source.trading_day.value() == event.trading_day.value() &&
                context.feed_sequence.value() == event.feed_sequence &&
                context.exchange_timestamp.value() == event.exchange_timestamp &&
                ((context.capture_timestamp.has_value()) ==
                 ((event.flags & flag(InterpretationEventFlag::HasCaptureTimestamp)) != 0)) &&
                (!context.capture_timestamp ||
                 context.capture_timestamp->value() == event.capture_timestamp) &&
                ((context.receive_timestamp.has_value()) ==
                 ((event.flags & flag(InterpretationEventFlag::HasReceiveTimestamp)) != 0)) &&
                (!context.receive_timestamp ||
                 context.receive_timestamp->value() == event.receive_timestamp) &&
                ((context.venue_instrument_id.has_value()) ==
                 ((event.flags & flag(InterpretationEventFlag::HasVenueInstrument)) != 0)) &&
                (!context.venue_instrument_id ||
                 context.venue_instrument_id->value() == event.venue_instrument_id)) {
                normalized = normalized_writer.take();
            }
        }
        if (normalized.empty()) return std::nullopt;
    }
    BinaryWriter writer;
    write_event_body(event, writer, normalized);
    return writer.take();
}

bool read_event_body(std::span<const std::uint8_t> body,
                     InterpretationEvent& event) noexcept {
    BinaryReader reader{body};
    bool commit = false;
    bool has_capture = false;
    bool has_receive = false;
    bool has_normalized = false;
    lob::domain::SourceIdentity source{};
    if (!reader.u32(event.schema_version) || !reader.u64(event.kinetic_sequence) ||
        !reader.u64(event.journal_sequence) ||
        !reader.u64(event.producer_timestamp_ns) || !reader.u8(event.record_type) ||
        !reader.u8(event.transition_status) || !reader.u16(event.error_code) ||
        !reader.u8(event.validity_before) || !reader.u8(event.validity_after) ||
        !reader.boolean(commit) || !reader.u8(event.control_kind) ||
        !reader.u16(event.reserved) || !reader.source_identity(source) ||
        !reader.u64(event.feed_sequence) || !reader.u64(event.exchange_timestamp) ||
        !reader.boolean(has_capture)) {
        return false;
    }
    event.commit_succeeded = commit ? 1 : 0;
    event.feed_id = source.feed_id;
    event.channel_id = source.channel_id;
    event.session_id = source.session_id;
    event.trading_day = source.trading_day;
    if (has_capture) {
        if (!reader.u64(event.capture_timestamp)) return false;
    } else {
        event.capture_timestamp = 0;
    }
    if (!reader.boolean(has_receive)) return false;
    if (has_receive) {
        if (!reader.u64(event.receive_timestamp)) return false;
    } else {
        event.receive_timestamp = 0;
    }
    if (!reader.u32(event.instrument_id) || !reader.u32(event.venue_instrument_id) ||
        !reader.u64(event.order_id) || !reader.u64(event.secondary_id) ||
        !reader.i64(event.price_ticks) || !reader.u8(event.price_scale) ||
        !reader.u64(event.quantity) || !reader.i64(event.quantity_delta) ||
        !reader.u8(event.event_type) || !reader.u8(event.side) ||
        !reader.u8(event.validity) || !reader.u32(event.flags) ||
        !reader.boolean(has_normalized)) {
        return false;
    }
    if ((event.flags & flag(InterpretationEventFlag::HasCaptureTimestamp)) !=
            (has_capture ? flag(InterpretationEventFlag::HasCaptureTimestamp) : 0) ||
        (event.flags & flag(InterpretationEventFlag::HasReceiveTimestamp)) !=
            (has_receive ? flag(InterpretationEventFlag::HasReceiveTimestamp) : 0) ||
        ((event.flags & flag(InterpretationEventFlag::HasNormalizedEvent)) !=
         (has_normalized ? flag(InterpretationEventFlag::HasNormalizedEvent) : 0))) {
        return false;
    }
    event.normalized_event = {};
    if (has_normalized) {
        std::uint32_t size = 0;
        std::span<const std::uint8_t> encoded;
        if (!reader.u32(size) || size == 0 || size > ProtocolCodec::maximum_frame_size ||
            !reader.view(size, encoded)) return false;
        BinaryReader normalized_reader{encoded};
        const auto decoded = journal::JournalEventCodec::decode(normalized_reader);
        if (!decoded || !normalized_reader.finish()) return false;
        event.normalized_event = *decoded.event;
    }
    if (!reader.finish() || !valid_event_shape(event)) return false;
    if (has_normalized && event.event_type != static_cast<std::uint8_t>(
            event.normalized_event.kind())) return false;
    return true;
}

bool valid_snapshot_header(const InterpretationSnapshotHeader& header) noexcept {
    return header.schema_version == InterpretationSnapshotHeader::current_schema_version &&
           header.validity <= StateValidity::Closed;
}

bool valid_control_request(const InterpretationControlRequest& request) noexcept {
    return request.schema_version ==
               InterpretationControlRequest::current_schema_version &&
           request.request_id != 0 && request.reserved == 0 &&
           static_cast<std::uint8_t>(request.kind) >=
               static_cast<std::uint8_t>(ControlRequestKind::Ping) &&
           static_cast<std::uint8_t>(request.kind) <=
               static_cast<std::uint8_t>(ControlRequestKind::RequestReplay);
}

bool valid_control_response(
    const InterpretationControlResponse& response) noexcept {
    if (response.schema_version !=
            InterpretationControlResponse::current_schema_version ||
        response.request_id == 0 || response.reserved != 0 ||
        static_cast<std::uint8_t>(response.status) <
            static_cast<std::uint8_t>(ControlResponseStatus::Ok) ||
        static_cast<std::uint8_t>(response.status) >
            static_cast<std::uint8_t>(ControlResponseStatus::ReplayUnavailable) ||
        static_cast<std::uint8_t>(response.replay_unavailable_reason) >
            static_cast<std::uint8_t>(ReplayUnavailableReason::InvalidHistory)) {
        return false;
    }
    const bool has_replay_metadata = response.replay_first_sequence != 0 ||
                                     response.replay_last_sequence != 0 ||
                                     response.replay_frame_count != 0;
    if (response.status == ControlResponseStatus::ReplayUnavailable) {
        return response.replay_unavailable_reason != ReplayUnavailableReason::None &&
               !has_replay_metadata;
    }
    if (response.status != ControlResponseStatus::ReplayAvailable) {
        return response.replay_unavailable_reason == ReplayUnavailableReason::None &&
               !has_replay_metadata;
    }
    if (response.replay_unavailable_reason != ReplayUnavailableReason::None)
        return false;
    if (!has_replay_metadata) return true;
    return response.replay_first_sequence != 0 &&
           response.replay_last_sequence >= response.replay_first_sequence &&
           response.replay_frame_count ==
               response.replay_last_sequence - response.replay_first_sequence + 1;
}

std::vector<std::uint8_t> snapshot_header_body(
    const InterpretationSnapshotHeader& header) {
    BinaryWriter writer;
    writer.u32(header.schema_version);
    writer.source_identity(header.source);
    writer.u64(header.last_feed_sequence.value());
    writer.u64(header.last_kinetic_sequence);
    writer.boolean(header.has_journal_sequence);
    writer.u64(header.journal_sequence);
    writer.u8(static_cast<std::uint8_t>(header.validity));
    writer.u32(StateDigest::schema_version);
    writer.raw(header.state_digest.bytes);
    writer.u32(header.instrument_count);
    writer.u64(header.active_order_count);
    return writer.take();
}

std::vector<std::uint8_t> control_request_body(
    const InterpretationControlRequest& request) {
    BinaryWriter writer;
    writer.u32(request.schema_version);
    writer.u64(request.request_id);
    writer.u8(static_cast<std::uint8_t>(request.kind));
    writer.u8(request.reserved);
    writer.u16(0);
    writer.u64(request.last_kinetic_sequence);
    return writer.take();
}

std::vector<std::uint8_t> control_response_body(
    const InterpretationControlResponse& response) {
    BinaryWriter writer;
    writer.u32(response.schema_version);
    writer.u64(response.request_id);
    writer.u8(static_cast<std::uint8_t>(response.status));
    writer.boolean(response.resync_required);
    writer.u8(response.reserved);
    writer.u8(static_cast<std::uint8_t>(response.replay_unavailable_reason));
    writer.u64(response.server_kinetic_sequence);
    writer.u64(response.acknowledged_kinetic_sequence);
    writer.u64(response.replay_first_sequence);
    writer.u64(response.replay_last_sequence);
    writer.u64(response.replay_frame_count);
    return writer.take();
}

FrameDecodeResult failure(DecodeError error) noexcept {
    return {std::nullopt, FrameType::Event, error, 0};
}

}  // namespace

std::optional<std::vector<std::uint8_t>> ProtocolCodec::encode_event(
    const InterpretationEvent& event) {
    const auto body = encode_event_body(event);
    return body ? frame(FrameType::Event, *body) : std::nullopt;
}

std::optional<std::vector<std::uint8_t>>
ProtocolCodec::encode_snapshot_header(
    const InterpretationSnapshotHeader& header) {
    if (!valid_snapshot_header(header)) return std::nullopt;
    return frame(FrameType::SnapshotHeader, snapshot_header_body(header));
}

std::optional<std::vector<std::uint8_t>>
ProtocolCodec::encode_snapshot_instrument(
    const InterpretationInstrument& instrument) {
    if (instrument.price_scale > lob::domain::Price::maximum_scale) return std::nullopt;
    BinaryWriter writer;
    writer.u32(instrument.instrument_id);
    writer.u32(instrument.venue_instrument_id);
    writer.u8(instrument.price_scale);
    writer.u64(instrument.round_lot_size);
    writer.raw(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(instrument.symbol.data()),
        instrument.symbol.size()});
    writer.u8(static_cast<std::uint8_t>(instrument.trading_state));
    writer.u32(instrument.last_trade_price_ticks);
    writer.u64(instrument.cumulative_volume);
    return frame(FrameType::SnapshotInstrument, writer.bytes());
}

std::optional<std::vector<std::uint8_t>> ProtocolCodec::encode_snapshot_order(
    const InterpretationOrder& order) {
    if (order.price_ticks <= 0 || order.quantity == 0 || order.side < 1 ||
        order.side > 2) return std::nullopt;
    BinaryWriter writer;
    writer.u32(order.instrument_id);
    writer.u64(order.venue_instrument_id);
    writer.u64(order.order_id);
    writer.i64(order.price_ticks);
    writer.u64(order.quantity);
    writer.u64(order.time_priority);
    writer.u8(order.side);
    writer.raw(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(order.participant.data()),
        order.participant.size()});
    return frame(FrameType::SnapshotOrder, writer.bytes());
}

std::vector<std::uint8_t> ProtocolCodec::encode_snapshot_end() {
    return *frame(FrameType::SnapshotEnd, {});
}

std::optional<std::vector<std::uint8_t>> ProtocolCodec::encode_control_request(
    const InterpretationControlRequest& request) {
    if (!valid_control_request(request)) return std::nullopt;
    return frame(FrameType::ControlRequest, control_request_body(request));
}

std::optional<std::vector<std::uint8_t>> ProtocolCodec::encode_control_response(
    const InterpretationControlResponse& response) {
    if (!valid_control_response(response)) return std::nullopt;
    return frame(FrameType::ControlResponse, control_response_body(response));
}

FrameDecodeResult ProtocolCodec::decode_one(
    std::span<const std::uint8_t> bytes) noexcept {
    if (bytes.size() < frame_header_size) return failure(DecodeError::Truncated);
    BinaryReader header_reader{bytes.first(frame_header_size)};
    std::array<std::uint8_t, 8> decoded_magic{};
    std::uint16_t version = 0;
    std::uint8_t encoded_type = 0;
    std::uint8_t flags = 0;
    std::uint32_t frame_size = 0;
    if (!header_reader.raw(decoded_magic) || !header_reader.u16(version) ||
        !header_reader.u8(encoded_type) || !header_reader.u8(flags) ||
        !header_reader.u32(frame_size) || !header_reader.finish())
        return failure(DecodeError::Truncated);
    if (decoded_magic != magic) return failure(DecodeError::InvalidMagic);
    if (version != protocol_version) return failure(DecodeError::UnsupportedVersion);
    if (flags != 0 || frame_size < frame_header_size)
        return failure(DecodeError::InvalidFrame);
    if (frame_size > maximum_frame_size) return failure(DecodeError::FrameTooLarge);
    if (frame_size > bytes.size()) return failure(DecodeError::Truncated);
    const auto type = static_cast<FrameType>(encoded_type);
    if (encoded_type < static_cast<std::uint8_t>(FrameType::Event) ||
        encoded_type > static_cast<std::uint8_t>(FrameType::ControlResponse))
        return failure(DecodeError::UnsupportedFrame);
    const auto body = bytes.subspan(frame_header_size, frame_size - frame_header_size);
    const auto finish = [&](FramePayload payload) {
        return FrameDecodeResult{std::move(payload), type, DecodeError::None,
                                 frame_size};
    };
    switch (type) {
    case FrameType::Event: {
        InterpretationEvent event{};
        if (!read_event_body(body, event)) return failure(DecodeError::InvalidEvent);
        return finish(event);
    }
    case FrameType::SnapshotHeader: {
        BinaryReader reader{body};
        InterpretationSnapshotHeader header{};
        std::uint32_t digest_schema = 0;
        std::uint64_t last_feed_sequence = 0;
        std::uint64_t last_kinetic_sequence = 0;
        std::uint8_t validity = 0;
        if (!reader.u32(header.schema_version) || !reader.source_identity(header.source) ||
            !reader.u64(last_feed_sequence) ||
            !reader.u64(last_kinetic_sequence) ||
            !reader.boolean(header.has_journal_sequence) || !reader.u64(header.journal_sequence) ||
            !reader.u8(validity) ||
            !reader.u32(digest_schema) ||
            !reader.raw(header.state_digest.bytes) || !reader.u32(header.instrument_count) ||
            !reader.u64(header.active_order_count) || !reader.finish() ||
            digest_schema != StateDigest::schema_version)
            return failure(DecodeError::InvalidSnapshot);
        header.last_feed_sequence = lob::domain::FeedSequence{last_feed_sequence};
        header.last_kinetic_sequence = last_kinetic_sequence;
        header.validity = static_cast<StateValidity>(validity);
        if (!valid_snapshot_header(header)) return failure(DecodeError::InvalidSnapshot);
        return finish(header);
    }
    case FrameType::SnapshotInstrument: {
        BinaryReader reader{body};
        InterpretationInstrument instrument{};
        std::uint8_t state = 0;
        if (!reader.u32(instrument.instrument_id) ||
            !reader.u32(instrument.venue_instrument_id) ||
            !reader.u8(instrument.price_scale) || !reader.u64(instrument.round_lot_size) ||
            !reader.raw(std::span<std::uint8_t>{
                reinterpret_cast<std::uint8_t*>(instrument.symbol.data()),
                instrument.symbol.size()}) || !reader.u8(state) ||
            !reader.u32(instrument.last_trade_price_ticks) ||
            !reader.u64(instrument.cumulative_volume) || !reader.finish() ||
            instrument.price_scale > lob::domain::Price::maximum_scale)
            return failure(DecodeError::InvalidSnapshot);
        instrument.trading_state = static_cast<char>(state);
        return finish(instrument);
    }
    case FrameType::SnapshotOrder: {
        BinaryReader reader{body};
        InterpretationOrder order{};
        if (!reader.u32(order.instrument_id) || !reader.u64(order.venue_instrument_id) ||
            !reader.u64(order.order_id) || !reader.i64(order.price_ticks) ||
            !reader.u64(order.quantity) || !reader.u64(order.time_priority) ||
            !reader.u8(order.side) || !reader.raw(std::span<std::uint8_t>{
                reinterpret_cast<std::uint8_t*>(order.participant.data()),
                order.participant.size()}) || !reader.finish() ||
            order.price_ticks <= 0 || order.quantity == 0 || order.side < 1 ||
            order.side > 2)
            return failure(DecodeError::InvalidSnapshot);
        return finish(order);
    }
    case FrameType::SnapshotEnd:
        if (!body.empty()) return failure(DecodeError::TrailingBytes);
        return finish(std::monostate{});
    case FrameType::ControlRequest: {
        BinaryReader reader{body};
        InterpretationControlRequest request{};
        std::uint8_t kind = 0;
        std::uint16_t reserved = 0;
        if (!reader.u32(request.schema_version) || !reader.u64(request.request_id) ||
            !reader.u8(kind) || !reader.u8(request.reserved) ||
            !reader.u16(reserved) || !reader.u64(request.last_kinetic_sequence) ||
            !reader.finish() || reserved != 0)
            return failure(DecodeError::InvalidFrame);
        request.kind = static_cast<ControlRequestKind>(kind);
        if (!valid_control_request(request))
            return failure(DecodeError::InvalidFrame);
        return finish(request);
    }
    case FrameType::ControlResponse: {
        BinaryReader reader{body};
        InterpretationControlResponse response{};
        std::uint8_t status = 0;
        bool resync_required = false;
        std::uint8_t reserved = 0;
        std::uint8_t replay_unavailable_reason = 0;
        if (!reader.u32(response.schema_version) ||
            !reader.u64(response.request_id) || !reader.u8(status) ||
            !reader.boolean(resync_required) || !reader.u8(reserved) ||
            !reader.u8(replay_unavailable_reason) ||
            !reader.u64(response.server_kinetic_sequence) ||
            !reader.u64(response.acknowledged_kinetic_sequence) ||
            !reader.u64(response.replay_first_sequence) ||
            !reader.u64(response.replay_last_sequence) ||
            !reader.u64(response.replay_frame_count) ||
            !reader.finish())
            return failure(DecodeError::InvalidFrame);
        response.status = static_cast<ControlResponseStatus>(status);
        response.resync_required = resync_required;
        response.reserved = reserved;
        response.replay_unavailable_reason =
            static_cast<ReplayUnavailableReason>(replay_unavailable_reason);
        if (!valid_control_response(response))
            return failure(DecodeError::InvalidFrame);
        return finish(response);
    }
    }
    return failure(DecodeError::UnsupportedFrame);
}

}  // namespace core::interpretation
