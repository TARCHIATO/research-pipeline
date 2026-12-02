#pragma once

#include "kinetic/performance/ClockCalibrationTrace.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::performance {

inline constexpr std::uint32_t kClockTraceWireMagic = 0x4B435452U;
inline constexpr std::uint16_t kClockTraceWireVersion = 1U;
inline constexpr std::size_t kClockTraceWireHeaderBytes = 48U;
inline constexpr std::size_t kClockTraceWireSampleBytes = 24U;

enum class ClockTraceCodecStatus : std::uint8_t {
    Valid = 0,
    BufferTooSmall = 1,
    InvalidMagic = 2,
    InvalidVersion = 3,
    InvalidHeader = 4,
    InvalidSampleSize = 5,
    CountOutOfRange = 6,
    SizeMismatch = 7,
    ChecksumMismatch = 8,
    TraceRejected = 9,
};

struct ClockTraceCodecResult final {
    ClockTraceCodecStatus status{ClockTraceCodecStatus::Valid};
    std::size_t bytes{};
    std::size_t samples{};

    [[nodiscard]] bool valid() const noexcept {
        return status == ClockTraceCodecStatus::Valid;
    }
};

namespace detail {

inline void putU16(std::byte* output, const std::uint16_t value) noexcept {
    output[0] = static_cast<std::byte>(value & 0xFFU);
    output[1] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

inline void putU32(std::byte* output, const std::uint32_t value) noexcept {
    for (std::size_t index = 0U; index < 4U; ++index) {
        output[index] =
            static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
    }
}

inline void putU64(std::byte* output, const std::uint64_t value) noexcept {
    for (std::size_t index = 0U; index < 8U; ++index) {
        output[index] =
            static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
    }
}

[[nodiscard]] inline std::uint16_t getU16(
    const std::byte* input) noexcept {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(input[0]) |
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(input[1]))
         << 8U));
}

[[nodiscard]] inline std::uint32_t getU32(
    const std::byte* input) noexcept {
    std::uint32_t result = 0U;
    for (std::size_t index = 0U; index < 4U; ++index) {
        result |= static_cast<std::uint32_t>(
                      std::to_integer<std::uint8_t>(input[index]))
                  << (index * 8U);
    }
    return result;
}

[[nodiscard]] inline std::uint64_t getU64(
    const std::byte* input) noexcept {
    std::uint64_t result = 0U;
    for (std::size_t index = 0U; index < 8U; ++index) {
        result |= static_cast<std::uint64_t>(
                      std::to_integer<std::uint8_t>(input[index]))
                  << (index * 8U);
    }
    return result;
}

[[nodiscard]] inline std::uint32_t checksum(
    const std::span<const std::byte> bytes) noexcept {
    std::uint32_t hash = 2166136261U;
    for (const std::byte byte : bytes) {
        hash ^= std::to_integer<std::uint8_t>(byte);
        hash *= 16777619U;
    }
    return hash;
}

}  // namespace detail

template <std::size_t MaxSamples>
struct ClockTraceWireBuffer final {
    static constexpr std::size_t kBytes =
        kClockTraceWireHeaderBytes + MaxSamples * kClockTraceWireSampleBytes;
    std::array<std::byte, kBytes> bytes{};
    std::size_t size{};
};

template <std::size_t MaxSamples>
[[nodiscard]] ClockTraceCodecResult encodeClockCalibrationTrace(
    const ClockCalibrationTrace<MaxSamples>& trace,
    ClockTraceWireBuffer<MaxSamples>& output) noexcept {
    const std::size_t sample_count = trace.size();
    const std::size_t payload_bytes =
        sample_count * kClockTraceWireSampleBytes;
    const std::size_t total_bytes =
        kClockTraceWireHeaderBytes + payload_bytes;
    output.bytes.fill(std::byte{0});
    detail::putU32(output.bytes.data(), kClockTraceWireMagic);
    detail::putU16(output.bytes.data() + 4U, kClockTraceWireVersion);
    detail::putU16(output.bytes.data() + 6U,
                   static_cast<std::uint16_t>(kClockTraceWireHeaderBytes));
    detail::putU16(output.bytes.data() + 8U,
                   static_cast<std::uint16_t>(kClockTraceWireSampleBytes));
    detail::putU32(output.bytes.data() + 12U,
                   static_cast<std::uint32_t>(sample_count));
    if (sample_count != 0U) {
        detail::putU64(output.bytes.data() + 16U,
                       trace.samples().front().sequence);
        detail::putU64(output.bytes.data() + 24U,
                       trace.samples().back().sequence);
    }
    std::byte* payload = output.bytes.data() + kClockTraceWireHeaderBytes;
    for (std::size_t index = 0U; index < sample_count; ++index) {
        const ClockCalibrationSample& sample = trace.samples()[index];
        detail::putU64(payload + index * kClockTraceWireSampleBytes,
                       sample.sequence);
        detail::putU64(payload + index * kClockTraceWireSampleBytes + 8U,
                       sample.producer_ts_ns);
        detail::putU64(payload + index * kClockTraceWireSampleBytes + 16U,
                       sample.consumer_ts_ns);
    }
    detail::putU32(output.bytes.data() + 32U,
                   detail::checksum(std::span<const std::byte>(
                       payload, payload_bytes)));
    output.size = total_bytes;
    return {ClockTraceCodecStatus::Valid, total_bytes, sample_count};
}

template <std::size_t MaxSamples>
[[nodiscard]] ClockTraceCodecResult decodeClockCalibrationTrace(
    const std::span<const std::byte> input,
    ClockCalibrationTrace<MaxSamples>& output) noexcept {
    if (input.size() < kClockTraceWireHeaderBytes) {
        return {ClockTraceCodecStatus::BufferTooSmall, input.size(), 0U};
    }
    if (detail::getU32(input.data()) != kClockTraceWireMagic) {
        return {ClockTraceCodecStatus::InvalidMagic, input.size(), 0U};
    }
    if (detail::getU16(input.data() + 4U) != kClockTraceWireVersion) {
        return {ClockTraceCodecStatus::InvalidVersion, input.size(), 0U};
    }
    if (detail::getU16(input.data() + 6U) != kClockTraceWireHeaderBytes) {
        return {ClockTraceCodecStatus::InvalidHeader, input.size(), 0U};
    }
    if (detail::getU16(input.data() + 8U) != kClockTraceWireSampleBytes) {
        return {ClockTraceCodecStatus::InvalidSampleSize, input.size(), 0U};
    }
    const std::uint32_t count = detail::getU32(input.data() + 12U);
    if (count > MaxSamples) {
        return {ClockTraceCodecStatus::CountOutOfRange, input.size(), count};
    }
    const std::size_t expected_bytes =
        kClockTraceWireHeaderBytes +
        static_cast<std::size_t>(count) * kClockTraceWireSampleBytes;
    if (input.size() != expected_bytes) {
        return {ClockTraceCodecStatus::SizeMismatch, input.size(), count};
    }
    const std::byte* payload = input.data() + kClockTraceWireHeaderBytes;
    if (detail::checksum(std::span<const std::byte>(
            payload, expected_bytes - kClockTraceWireHeaderBytes)) !=
        detail::getU32(input.data() + 32U)) {
        return {ClockTraceCodecStatus::ChecksumMismatch, input.size(), count};
    }

    ClockCalibrationTrace<MaxSamples> decoded;
    for (std::size_t index = 0U; index < count; ++index) {
        const std::byte* encoded =
            payload + index * kClockTraceWireSampleBytes;
        const ClockTraceAddResult added = decoded.add(
            {detail::getU64(encoded), detail::getU64(encoded + 8U),
             detail::getU64(encoded + 16U)});
        if (!added.accepted()) {
            return {ClockTraceCodecStatus::TraceRejected, input.size(), index};
        }
    }
    if (count != 0U &&
        (decoded.samples().front().sequence != detail::getU64(input.data() + 16U) ||
         decoded.samples().back().sequence != detail::getU64(input.data() + 24U))) {
        return {ClockTraceCodecStatus::TraceRejected, input.size(), count};
    }
    output = decoded;
    return {ClockTraceCodecStatus::Valid, input.size(), count};
}

}  // namespace kinetic::performance
