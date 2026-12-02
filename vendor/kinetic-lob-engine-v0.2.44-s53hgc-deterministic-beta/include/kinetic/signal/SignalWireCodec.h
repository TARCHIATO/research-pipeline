#pragma once

#include "kinetic/signal/SignalPublication.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace kinetic::signal {

inline constexpr std::uint32_t kSignalWireMagic = 0x4B534F57U;
inline constexpr std::uint16_t kSignalWireVersion = 1U;
inline constexpr std::size_t kSignalWireHeaderBytes = 24U;
inline constexpr std::size_t kSignalWirePayloadBytes = 80U;
inline constexpr std::size_t kSignalWireFrameBytes =
    kSignalWireHeaderBytes + kSignalWirePayloadBytes;

static_assert(sizeof(float) == sizeof(std::uint32_t));
static_assert(std::numeric_limits<float>::is_iec559,
              "signal wire version 1 requires IEEE-754 binary32");

using SignalWireFrame = std::array<std::byte, kSignalWireFrameBytes>;

enum class SignalWireCodecStatus : std::uint8_t {
  Valid = 0,
  InvalidNativeRecord = 1,
  BufferTooSmall = 2,
  SizeMismatch = 3,
  InvalidMagic = 4,
  InvalidWireVersion = 5,
  InvalidHeaderSize = 6,
  InvalidPayloadSize = 7,
  InvalidNativeSchema = 8,
  UnsupportedFrameFlags = 9,
  NonZeroReserved = 10,
  ChecksumMismatch = 11,
  DecodedRecordRejected = 12,
};

struct SignalWireCodecResult final {
  SignalWireCodecStatus status{SignalWireCodecStatus::InvalidNativeRecord};
  std::size_t bytes{};

  [[nodiscard]] bool valid() const noexcept {
    return status == SignalWireCodecStatus::Valid;
  }
};

[[nodiscard]] SignalWireCodecResult
encodeSignalWireFrame(const PublishedSignalRecord &record,
                      SignalWireFrame &output) noexcept;

[[nodiscard]] SignalWireCodecResult
decodeSignalWireFrame(std::span<const std::byte> input,
                      PublishedSignalRecord &output) noexcept;

[[nodiscard]] std::uint64_t
signalWireFrameFingerprint(const SignalWireFrame &frame) noexcept;

} // namespace kinetic::signal
