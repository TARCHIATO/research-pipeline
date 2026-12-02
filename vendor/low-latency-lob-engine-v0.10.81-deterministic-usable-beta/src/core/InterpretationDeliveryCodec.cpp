#include "core/InterpretationDeliveryCodec.h"

#include <array>
#include <limits>

#include "core/PortableBinary.h"
#include "utils/Sha256.h"

namespace core::interpretation {
namespace {

using core::portable::BinaryReader;
using core::portable::BinaryWriter;

constexpr std::array<std::uint8_t, 8> record_magic{
    'L', 'O', 'B', 'D', 'L', 'V', '1', 0};
constexpr std::array<std::uint8_t, 8> commit_magic{
    'L', 'O', 'B', 'D', 'O', 'N', 'E', 0};

lob::utils::Sha256::Digest digest(
    std::span<const std::uint8_t> bytes) noexcept {
    lob::utils::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    return hash.finish();
}

DeliveryRecordDecodeResult failure(
    DeliveryRecordDecodeError error) noexcept {
    return {std::nullopt, error, 0};
}

bool valid_type(std::uint8_t type) noexcept {
    return type <= static_cast<std::uint8_t>(DeliveryRecordType::LiveEvent);
}

bool valid_transaction_identity(
    DeliveryRecordType type, std::uint64_t transaction_id) noexcept {
    return type == DeliveryRecordType::LiveEvent
        ? transaction_id == 0
        : transaction_id != 0;
}

std::optional<std::vector<std::uint8_t>> encode_payload(
    const InterpretationDeliveryRecord& record) {
    switch (record.type) {
    case DeliveryRecordType::SnapshotBegin:
        return ProtocolCodec::encode_snapshot_header(record.snapshot_header);
    case DeliveryRecordType::SnapshotInstrument:
        return ProtocolCodec::encode_snapshot_instrument(record.instrument);
    case DeliveryRecordType::SnapshotOrder:
        return ProtocolCodec::encode_snapshot_order(record.order);
    case DeliveryRecordType::SnapshotCommit:
    case DeliveryRecordType::ReplayCommit:
        return std::vector<std::uint8_t>{};
    case DeliveryRecordType::ReplayBegin:
        if (record.replay_header.status !=
            ControlResponseStatus::ReplayAvailable) return std::nullopt;
        return ProtocolCodec::encode_control_response(record.replay_header);
    case DeliveryRecordType::ReplayEvent:
    case DeliveryRecordType::LiveEvent:
        return ProtocolCodec::encode_event(record.event);
    }
    return std::nullopt;
}

bool decode_payload(DeliveryRecordType type,
                    std::span<const std::uint8_t> payload,
                    InterpretationDeliveryRecord& record) noexcept {
    if (type == DeliveryRecordType::SnapshotCommit ||
        type == DeliveryRecordType::ReplayCommit) return payload.empty();
    const auto decoded = ProtocolCodec::decode_one(payload);
    if (!decoded || decoded.consumed != payload.size()) return false;
    switch (type) {
    case DeliveryRecordType::SnapshotBegin: {
        const auto* value =
            std::get_if<InterpretationSnapshotHeader>(&*decoded.payload);
        if (decoded.type != FrameType::SnapshotHeader || value == nullptr)
            return false;
        record.snapshot_header = *value;
        return true;
    }
    case DeliveryRecordType::SnapshotInstrument: {
        const auto* value =
            std::get_if<InterpretationInstrument>(&*decoded.payload);
        if (decoded.type != FrameType::SnapshotInstrument || value == nullptr)
            return false;
        record.instrument = *value;
        return true;
    }
    case DeliveryRecordType::SnapshotOrder: {
        const auto* value =
            std::get_if<InterpretationOrder>(&*decoded.payload);
        if (decoded.type != FrameType::SnapshotOrder || value == nullptr)
            return false;
        record.order = *value;
        return true;
    }
    case DeliveryRecordType::ReplayBegin: {
        const auto* value =
            std::get_if<InterpretationControlResponse>(&*decoded.payload);
        if (decoded.type != FrameType::ControlResponse || value == nullptr ||
            value->status != ControlResponseStatus::ReplayAvailable)
            return false;
        record.replay_header = *value;
        return true;
    }
    case DeliveryRecordType::ReplayEvent:
    case DeliveryRecordType::LiveEvent: {
        const auto* value =
            std::get_if<InterpretationEvent>(&*decoded.payload);
        if (decoded.type != FrameType::Event || value == nullptr) return false;
        record.event = *value;
        return true;
    }
    case DeliveryRecordType::SnapshotCommit:
    case DeliveryRecordType::ReplayCommit:
        return false;
    }
    return false;
}

}  // namespace

std::optional<std::vector<std::uint8_t>>
InterpretationDeliveryRecordCodec::encode(
    const InterpretationDeliveryRecord& record,
    const DeliveryRecordCodecLimits& limits) {
    if (!valid_transaction_identity(record.type, record.transaction_id) ||
        limits.maximum_record_bytes < minimum_record_size) return std::nullopt;
    const auto payload = encode_payload(record);
    if (!payload || payload->size() > std::numeric_limits<std::uint32_t>::max() ||
        payload->size() > limits.maximum_record_bytes - minimum_record_size)
        return std::nullopt;
    const auto total_size = minimum_record_size + payload->size();
    if (total_size > std::numeric_limits<std::uint32_t>::max())
        return std::nullopt;

    BinaryWriter writer(total_size);
    writer.raw(record_magic);
    writer.u16(format_version);
    writer.u8(static_cast<std::uint8_t>(record.type));
    writer.u8(0);
    writer.u32(static_cast<std::uint32_t>(total_size));
    writer.u64(record.transaction_id);
    writer.u32(static_cast<std::uint32_t>(payload->size()));
    writer.u32(0);
    writer.raw(*payload);
    writer.raw(digest(writer.bytes()));
    writer.u64(total_size);
    writer.raw(commit_magic);
    if (writer.bytes().size() != total_size) return std::nullopt;
    return writer.take();
}

DeliveryRecordDecodeResult InterpretationDeliveryRecordCodec::decode_one(
    std::span<const std::uint8_t> bytes,
    const DeliveryRecordCodecLimits& limits) noexcept {
    if (bytes.size() < header_size)
        return failure(DeliveryRecordDecodeError::Truncated);
    std::array<std::uint8_t, 8> magic{};
    std::uint16_t version = 0;
    std::uint8_t encoded_type = 0;
    std::uint8_t flags = 0;
    std::uint32_t total_size = 0;
    std::uint64_t transaction_id = 0;
    std::uint32_t payload_size = 0;
    std::uint32_t reserved = 0;
    BinaryReader header{bytes.first(header_size)};
    if (!header.raw(magic) || !header.u16(version) ||
        !header.u8(encoded_type) || !header.u8(flags) ||
        !header.u32(total_size) || !header.u64(transaction_id) ||
        !header.u32(payload_size) || !header.u32(reserved) ||
        !header.finish()) return failure(DeliveryRecordDecodeError::Truncated);
    if (magic != record_magic)
        return failure(DeliveryRecordDecodeError::InvalidMagic);
    if (version != format_version)
        return failure(DeliveryRecordDecodeError::UnsupportedVersion);
    if (!valid_type(encoded_type))
        return failure(DeliveryRecordDecodeError::UnsupportedType);
    const auto type = static_cast<DeliveryRecordType>(encoded_type);
    if (flags != 0 || reserved != 0 || total_size < minimum_record_size ||
        payload_size != total_size - minimum_record_size ||
        !valid_transaction_identity(type, transaction_id))
        return failure(DeliveryRecordDecodeError::InvalidHeader);
    if (total_size > limits.maximum_record_bytes)
        return failure(DeliveryRecordDecodeError::RecordTooLarge);
    if (bytes.size() < total_size)
        return failure(DeliveryRecordDecodeError::Truncated);

    const auto payload = bytes.subspan(header_size, payload_size);
    const auto footer = bytes.subspan(header_size + payload_size, footer_size);
    lob::utils::Sha256::Digest stored_digest{};
    std::uint64_t footer_size_value = 0;
    std::array<std::uint8_t, 8> footer_magic{};
    BinaryReader footer_reader{footer};
    if (!footer_reader.raw(stored_digest) ||
        !footer_reader.u64(footer_size_value) ||
        !footer_reader.raw(footer_magic) || !footer_reader.finish())
        return failure(DeliveryRecordDecodeError::Truncated);
    if (footer_size_value != total_size || footer_magic != commit_magic ||
        stored_digest != digest(bytes.first(header_size + payload_size)))
        return failure(DeliveryRecordDecodeError::IntegrityMismatch);

    InterpretationDeliveryRecord record{};
    record.type = type;
    record.transaction_id = transaction_id;
    if (!decode_payload(type, payload, record))
        return failure(DeliveryRecordDecodeError::InvalidPayload);
    return {std::move(record), DeliveryRecordDecodeError::None, total_size};
}

}  // namespace core::interpretation
