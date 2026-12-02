#pragma once

#include "kinetic/signal/SignalTransportSession.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::signal {

inline constexpr std::uint32_t kSignalSessionWireMagic = 0x4353534BU;
inline constexpr std::size_t kSignalSessionWireHeaderBytes = 16U;
inline constexpr std::size_t kSignalSessionWirePayloadBytes = 48U;
inline constexpr std::size_t kSignalSessionWireFrameBytes = 64U;

enum class SignalSessionWireType : std::uint8_t {
  Offer = 1,
  Ack = 2,
  Commit = 3,
};

using SignalSessionWireFrame =
    std::array<std::byte, kSignalSessionWireFrameBytes>;

enum class SignalSessionWireCodecStatus : std::uint8_t {
  Valid = 0,
  InvalidNativeMessage = 1,
  BufferTooSmall = 2,
  SizeMismatch = 3,
  InvalidMagic = 4,
  InvalidProtocolVersion = 5,
  UnexpectedMessageType = 6,
  InvalidHeaderSize = 7,
  InvalidPayloadSize = 8,
  UnsupportedFlags = 9,
  NonZeroReserved = 10,
  PayloadChecksumMismatch = 11,
  SemanticChecksumMismatch = 12,
  ContractMismatch = 13,
};

struct SignalSessionWireCodecResult final {
  SignalSessionWireCodecStatus status{
      SignalSessionWireCodecStatus::InvalidNativeMessage};
  std::size_t bytes{};

  [[nodiscard]] bool valid() const noexcept {
    return status == SignalSessionWireCodecStatus::Valid;
  }
};

[[nodiscard]] SignalSessionWireCodecResult
encodeSignalSessionWire(const SignalSessionOffer &message,
                        SignalSessionWireFrame &output) noexcept;
[[nodiscard]] SignalSessionWireCodecResult
encodeSignalSessionWire(const SignalSessionAck &message,
                        SignalSessionWireFrame &output) noexcept;
[[nodiscard]] SignalSessionWireCodecResult
encodeSignalSessionWire(const SignalSessionCommit &message,
                        SignalSessionWireFrame &output) noexcept;

[[nodiscard]] SignalSessionWireCodecResult
decodeSignalSessionWire(std::span<const std::byte> input,
                        SignalSessionOffer &output) noexcept;
[[nodiscard]] SignalSessionWireCodecResult
decodeSignalSessionWire(std::span<const std::byte> input,
                        SignalSessionAck &output) noexcept;
[[nodiscard]] SignalSessionWireCodecResult
decodeSignalSessionWire(std::span<const std::byte> input,
                        SignalSessionCommit &output) noexcept;

} // namespace kinetic::signal
