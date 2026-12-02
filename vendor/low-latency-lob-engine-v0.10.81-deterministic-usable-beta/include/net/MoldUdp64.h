#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

#include "core/MethodTrace.h"
#include "wire/BigEndianReader.h"
#include "wire/BigEndianWriter.h"

namespace net {

inline constexpr std::size_t mold_session_size = 10;
inline constexpr std::size_t mold_header_size = 20;
inline constexpr std::size_t mold_sequence_offset = 10;
inline constexpr std::size_t mold_count_offset = 18;
inline constexpr std::uint16_t mold_heartbeat_count = 0;
inline constexpr std::uint16_t mold_end_of_session_count = 0xffff;

enum class MoldPacketKind : std::uint8_t {
    Data,
    Heartbeat,
    EndOfSession,
};

enum class MoldParseError : std::uint8_t {
    None,
    NullPayload,
    TruncatedHeader,
    TruncatedLength,
    TruncatedMessage,
    UnexpectedTrailingBytes,
    SequenceOverflow,
};

// A view is valid only when produced by parse_mold_packet. Session bytes are
// exact identities; spaces and zero bytes are retained and never trimmed.
struct MoldPacketView final {
    const std::uint8_t* payload = nullptr;
    std::uint32_t length = 0;
    std::string_view session{};
    std::uint64_t first_sequence = 0;
    std::uint16_t message_count = 0;
    MoldPacketKind kind = MoldPacketKind::Data;
};

struct MoldMessageView final {
    const std::uint8_t* data;
    std::uint16_t length;
    std::uint64_t sequence_number;
};

[[nodiscard]] inline MoldParseError parse_mold_packet(
    const std::uint8_t* payload,
    std::uint32_t length,
    MoldPacketView& output) noexcept {
    output = {};
    if (payload == nullptr) return MoldParseError::NullPayload;
    if (length < mold_header_size) return MoldParseError::TruncatedHeader;

    const lob::wire::Bytes bytes{payload, length};
    const auto first_sequence = lob::wire::read_u64(bytes, mold_sequence_offset);
    const auto message_count = lob::wire::read_u16(bytes, mold_count_offset);
    if (!first_sequence || !message_count) return MoldParseError::TruncatedHeader;

    MoldPacketView candidate{
        payload,
        length,
        std::string_view{reinterpret_cast<const char*>(payload), mold_session_size},
        *first_sequence,
        *message_count,
        MoldPacketKind::Data,
    };

    if (*message_count == mold_heartbeat_count ||
        *message_count == mold_end_of_session_count) {
        if (length != mold_header_size) {
            return MoldParseError::UnexpectedTrailingBytes;
        }
        candidate.kind = *message_count == mold_heartbeat_count
            ? MoldPacketKind::Heartbeat
            : MoldPacketKind::EndOfSession;
        output = candidate;
        return MoldParseError::None;
    }

    const std::uint64_t sequence_increment = *message_count - 1U;
    if (*first_sequence >
        std::numeric_limits<std::uint64_t>::max() - sequence_increment) {
        return MoldParseError::SequenceOverflow;
    }

    std::size_t offset = mold_header_size;
    for (std::uint16_t index = 0; index < *message_count; ++index) {
        const auto message_length = lob::wire::read_u16(bytes, offset);
        if (!message_length) return MoldParseError::TruncatedLength;
        offset += sizeof(std::uint16_t);
        if (!lob::wire::contains(bytes, offset, *message_length)) {
            return MoldParseError::TruncatedMessage;
        }
        offset += *message_length;
    }
    if (offset != bytes.size()) return MoldParseError::UnexpectedTrailingBytes;

    output = candidate;
    return MoldParseError::None;
}

// Iteration is intentionally separate from validation: callers can inspect
// packet/session metadata first, and no message callback occurs until the
// complete datagram has been proven well-formed.
template <typename MessageHandler>
inline void for_each_mold_message(
    const MoldPacketView& packet, MessageHandler&& handler) {
    METHOD_TRACE("net::for_each_mold_message");
    if (packet.kind != MoldPacketKind::Data) return;

    const lob::wire::Bytes bytes{packet.payload, packet.length};
    std::size_t offset = mold_header_size;
    for (std::uint16_t index = 0; index < packet.message_count; ++index) {
        const std::uint16_t message_length = *lob::wire::read_u16(bytes, offset);
        offset += sizeof(std::uint16_t);
        handler(MoldMessageView{packet.payload + offset, message_length,
                                packet.first_sequence + index});
        offset += message_length;
    }
}

template <typename MessageHandler>
[[nodiscard]] inline bool for_each_mold_message(
    const std::uint8_t* payload,
    std::uint32_t length,
    MessageHandler&& handler) {
    MoldPacketView packet;
    if (parse_mold_packet(payload, length, packet) != MoldParseError::None) {
        return false;
    }
    for_each_mold_message(packet, static_cast<MessageHandler&&>(handler));
    return true;
}

using MoldRequestPacket = std::array<std::uint8_t, mold_header_size>;

[[nodiscard]] inline std::optional<MoldRequestPacket> make_mold_request(
    std::string_view session,
    std::uint64_t first_sequence,
    std::uint16_t requested_message_count) noexcept {
    if (session.size() != mold_session_size || requested_message_count == 0) {
        return std::nullopt;
    }
    MoldRequestPacket packet{};
    for (std::size_t index = 0; index < mold_session_size; ++index) {
        packet[index] = static_cast<std::uint8_t>(session[index]);
    }
    const lob::wire::MutableBytes bytes{packet};
    if (!lob::wire::write_u64(bytes, mold_sequence_offset, first_sequence) ||
        !lob::wire::write_u16(bytes, mold_count_offset,
                              requested_message_count)) {
        return std::nullopt;
    }
    return packet;
}

}  // namespace net
