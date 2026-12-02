#pragma once

#include "kinetic/contract/CanonicalRecord.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace kinetic::replay {

inline constexpr std::uint32_t kTraceMagic = 0x4B545231U;  // "KTR1"
inline constexpr std::uint16_t kTraceVersion = 1U;
inline constexpr std::size_t kTraceHeaderBytes = 32U;
inline constexpr std::size_t kTracePayloadBytes = 128U;
inline constexpr std::size_t kTraceFrameBytes =
    kTraceHeaderBytes + kTracePayloadBytes;

enum class TraceFrameType : std::uint16_t {
    CanonicalRecord = 1U,
};

enum class TraceDecodeStatus : std::uint8_t {
    Applied = 0,
    Truncated = 1,
    BadMagic = 2,
    UnsupportedVersion = 3,
    UnsupportedType = 4,
    BadLength = 5,
    BadChecksum = 6,
    InvalidRecord = 7,
};

struct DecodedTraceFrame final {
    std::uint64_t session_id{};
    contract::CanonicalRecord record{};
};

[[nodiscard]] inline std::uint32_t traceChecksum(
    const std::span<const std::byte> bytes) noexcept {
    std::uint32_t hash = 2166136261U;
    for (const std::byte value : bytes) {
        hash ^= std::to_integer<std::uint8_t>(value);
        hash *= 16777619U;
    }
    return hash;
}

namespace detail {

inline void putU16(const std::span<std::byte> out, const std::size_t offset,
                   const std::uint16_t value) noexcept {
    out[offset] = std::byte{static_cast<std::uint8_t>(value)};
    out[offset + 1U] = std::byte{static_cast<std::uint8_t>(value >> 8U)};
}

inline void putU32(const std::span<std::byte> out, const std::size_t offset,
                   const std::uint32_t value) noexcept {
    for (std::size_t byte = 0U; byte < sizeof(value); ++byte) {
        out[offset + byte] =
            std::byte{static_cast<std::uint8_t>(value >> (byte * 8U))};
    }
}

inline void putU64(const std::span<std::byte> out, const std::size_t offset,
                   const std::uint64_t value) noexcept {
    for (std::size_t byte = 0U; byte < sizeof(value); ++byte) {
        out[offset + byte] =
            std::byte{static_cast<std::uint8_t>(value >> (byte * 8U))};
    }
}

[[nodiscard]] inline std::uint16_t getU16(
    const std::span<const std::byte> input, const std::size_t offset) noexcept {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(input[offset])) |
           static_cast<std::uint16_t>(
               std::to_integer<std::uint8_t>(input[offset + 1U]) << 8U);
}

[[nodiscard]] inline std::uint32_t getU32(
    const std::span<const std::byte> input, const std::size_t offset) noexcept {
    std::uint32_t value = 0U;
    for (std::size_t byte = 0U; byte < sizeof(value); ++byte) {
        value |= static_cast<std::uint32_t>(
                     std::to_integer<std::uint8_t>(input[offset + byte]))
                 << (byte * 8U);
    }
    return value;
}

[[nodiscard]] inline std::uint64_t getU64(
    const std::span<const std::byte> input, const std::size_t offset) noexcept {
    std::uint64_t value = 0U;
    for (std::size_t byte = 0U; byte < sizeof(value); ++byte) {
        value |= static_cast<std::uint64_t>(
                     std::to_integer<std::uint8_t>(input[offset + byte]))
                 << (byte * 8U);
    }
    return value;
}

inline void encodePayload(const contract::CanonicalRecord& record,
                          const std::span<std::byte> payload) noexcept {
    std::fill(payload.begin(), payload.end(), std::byte{0});
    putU64(payload, 0U, record.kinetic_sequence);
    putU64(payload, 8U, record.feed_sequence);
    putU64(payload, 16U, record.receive_ts_ns);
    putU64(payload, 24U, record.engine_pub_ts_ns);
    putU32(payload, 32U, record.instrument_id);
    putU32(payload, 36U, static_cast<std::uint32_t>(record.price_ticks));
    putU64(payload, 40U, record.order_id);
    putU64(payload, 48U, record.size_lots);
    payload[56U] = std::byte{static_cast<std::uint8_t>(record.event_type)};
    payload[57U] = std::byte{static_cast<std::uint8_t>(record.side)};
    putU16(payload, 58U, record.flags);
    std::memcpy(payload.data() + 60U, record.signal_payload.data(),
                record.signal_payload.size());
}

[[nodiscard]] inline contract::CanonicalRecord decodePayload(
    const std::span<const std::byte> payload) noexcept {
    contract::CanonicalRecord record{};
    record.kinetic_sequence = getU64(payload, 0U);
    record.feed_sequence = getU64(payload, 8U);
    record.receive_ts_ns = getU64(payload, 16U);
    record.engine_pub_ts_ns = getU64(payload, 24U);
    record.instrument_id = getU32(payload, 32U);
    record.price_ticks = static_cast<std::int32_t>(getU32(payload, 36U));
    record.order_id = getU64(payload, 40U);
    record.size_lots = getU64(payload, 48U);
    record.event_type = static_cast<contract::EventType>(
        std::to_integer<std::uint8_t>(payload[56U]));
    record.side = static_cast<contract::Side>(
        std::to_integer<std::uint8_t>(payload[57U]));
    record.flags = getU16(payload, 58U);
    std::memcpy(record.signal_payload.data(), payload.data() + 60U,
                record.signal_payload.size());
    return record;
}

}  // namespace detail

[[nodiscard]] inline bool encodeTraceFrame(
    const std::uint64_t session_id, const contract::CanonicalRecord& record,
    const std::span<std::byte> out) noexcept {
    if (out.size() < kTraceFrameBytes || !contract::validate(record)) {
        return false;
    }
    const std::span<std::byte> payload =
        out.subspan(kTraceHeaderBytes, kTracePayloadBytes);
    detail::encodePayload(record, payload);
    detail::putU32(out, 0U, kTraceMagic);
    detail::putU16(out, 4U, kTraceVersion);
    detail::putU16(out, 6U,
                   static_cast<std::uint16_t>(TraceFrameType::CanonicalRecord));
    detail::putU64(out, 8U, session_id);
    detail::putU64(out, 16U, record.kinetic_sequence);
    detail::putU32(out, 24U, static_cast<std::uint32_t>(kTracePayloadBytes));
    detail::putU32(out, 28U, traceChecksum(payload));
    return true;
}

[[nodiscard]] inline TraceDecodeStatus decodeTraceFrame(
    const std::span<const std::byte> frame, DecodedTraceFrame& out) noexcept {
    if (frame.size() < kTraceHeaderBytes) {
        return TraceDecodeStatus::Truncated;
    }
    if (detail::getU32(frame, 0U) != kTraceMagic) {
        return TraceDecodeStatus::BadMagic;
    }
    if (detail::getU16(frame, 4U) != kTraceVersion) {
        return TraceDecodeStatus::UnsupportedVersion;
    }
    if (detail::getU16(frame, 6U) !=
        static_cast<std::uint16_t>(TraceFrameType::CanonicalRecord)) {
        return TraceDecodeStatus::UnsupportedType;
    }
    if (detail::getU32(frame, 24U) != kTracePayloadBytes ||
        frame.size() != kTraceFrameBytes) {
        return TraceDecodeStatus::BadLength;
    }
    const std::span<const std::byte> payload =
        frame.subspan(kTraceHeaderBytes, kTracePayloadBytes);
    if (detail::getU32(frame, 28U) != traceChecksum(payload)) {
        return TraceDecodeStatus::BadChecksum;
    }
    out.session_id = detail::getU64(frame, 8U);
    out.record = detail::decodePayload(payload);
    if (out.record.kinetic_sequence != detail::getU64(frame, 16U) ||
        !contract::validate(out.record)) {
        return TraceDecodeStatus::InvalidRecord;
    }
    return TraceDecodeStatus::Applied;
}

}  // namespace kinetic::replay
