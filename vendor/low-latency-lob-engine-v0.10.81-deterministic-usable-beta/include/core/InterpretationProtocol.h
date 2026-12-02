#ifndef CORE_INTERPRETATION_PROTOCOL_H
#define CORE_INTERPRETATION_PROTOCOL_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include "core/InterpretationExport.h"

namespace core::interpretation {

// This is a wire protocol. It must never be replaced by sizeof() of one of
// the in-process export structures: those structures contain host ABI layout
// and are deliberately not an IPC contract.
enum class FrameType : std::uint8_t {
    Event = 1,
    SnapshotHeader = 2,
    SnapshotInstrument = 3,
    SnapshotOrder = 4,
    SnapshotEnd = 5,
    ControlRequest = 6,
    ControlResponse = 7,
};

// Control frames use the same bounded framing as the data stream, but are
// intended for a separate private control endpoint. Keeping the two frame
// kinds explicit prevents a control client from being mistaken for a data
// consumer and gives a future network transport an unambiguous contract.
enum class ControlRequestKind : std::uint8_t {
    Ping = 1,
    RequestResynchronization = 2,
    Acknowledge = 3,
    RequestReplay = 4,
};

enum class ControlResponseStatus : std::uint8_t {
    Ok = 1,
    ResyncRequired = 2,
    Rejected = 3,
    Unsupported = 4,
    ReplayAvailable = 5,
    ReplayUnavailable = 6,
};

enum class ReplayUnavailableReason : std::uint8_t {
    None = 0,
    Disabled = 1,
    Empty = 2,
    BeforeWindow = 3,
    AheadOfWindow = 4,
    ResourceLimit = 5,
    InvalidHistory = 6,
};

struct InterpretationControlRequest final {
    static constexpr std::uint32_t current_schema_version = 2;

    std::uint32_t schema_version = current_schema_version;
    std::uint64_t request_id = 0;
    ControlRequestKind kind = ControlRequestKind::Ping;
    std::uint8_t reserved = 0;
    // For an acknowledgement or resynchronization request this is the last
    // kinetic sequence the client has applied. Zero means "no sequence".
    std::uint64_t last_kinetic_sequence = 0;
};

struct InterpretationControlResponse final {
    static constexpr std::uint32_t current_schema_version = 3;

    std::uint32_t schema_version = current_schema_version;
    std::uint64_t request_id = 0;
    ControlResponseStatus status = ControlResponseStatus::Ok;
    bool resync_required = false;
    std::uint8_t reserved = 0;
    ReplayUnavailableReason replay_unavailable_reason =
        ReplayUnavailableReason::None;
    std::uint64_t server_kinetic_sequence = 0;
    std::uint64_t acknowledged_kinetic_sequence = 0;
    std::uint64_t replay_first_sequence = 0;
    std::uint64_t replay_last_sequence = 0;
    std::uint64_t replay_frame_count = 0;
};

enum class DecodeError : std::uint8_t {
    None,
    Truncated,
    InvalidMagic,
    UnsupportedVersion,
    UnsupportedFrame,
    InvalidFrame,
    FrameTooLarge,
    InvalidEvent,
    InvalidSnapshot,
    TrailingBytes,
};

using FramePayload = std::variant<
    std::monostate,
    InterpretationEvent,
    InterpretationSnapshotHeader,
    InterpretationInstrument,
    InterpretationOrder,
    InterpretationControlRequest,
    InterpretationControlResponse>;

struct FrameDecodeResult final {
    std::optional<FramePayload> payload;
    FrameType type = FrameType::Event;
    DecodeError error = DecodeError::None;
    std::size_t consumed = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return payload.has_value() && error == DecodeError::None;
    }
};

class ProtocolCodec final {
public:
    static constexpr std::array<std::uint8_t, 8> magic{
        'L', 'O', 'B', 'I', 'P', 'C', '1', 0};
    static constexpr std::uint16_t protocol_version = 1;
    static constexpr std::size_t frame_header_size = 16;
    static constexpr std::uint32_t maximum_frame_size = 1u << 20;

    // All encoders return one complete frame. A caller can concatenate frames
    // and use decode_one repeatedly without copying the input stream.
    [[nodiscard]] static std::optional<std::vector<std::uint8_t>> encode_event(
        const InterpretationEvent& event);

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>>
    encode_snapshot_header(const InterpretationSnapshotHeader& header);

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>>
    encode_snapshot_instrument(const InterpretationInstrument& instrument);

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>>
    encode_snapshot_order(const InterpretationOrder& order);

    [[nodiscard]] static std::vector<std::uint8_t> encode_snapshot_end();

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>>
    encode_control_request(const InterpretationControlRequest& request);

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>>
    encode_control_response(const InterpretationControlResponse& response);

    // Decodes exactly one frame. Additional bytes are intentionally left for
    // the next call; a valid frame reports its exact consumed byte count.
    [[nodiscard]] static FrameDecodeResult decode_one(
        std::span<const std::uint8_t> bytes) noexcept;
};

}  // namespace core::interpretation

#endif
