#pragma once

#include "kinetic/signal/SignalQuarantineOfflineReplaySession.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::signal {

inline constexpr std::uint32_t kSignalQuarantineOfflineTranscriptWireMagic =
    0x4B4F5452U;
inline constexpr std::uint16_t kSignalQuarantineOfflineTranscriptWireVersion =
    1U;
inline constexpr std::size_t kSignalQuarantineOfflineTranscriptHeaderBytes =
    112U;
inline constexpr std::size_t kSignalQuarantineOfflineTranscriptEntryBytes = 72U;
inline constexpr std::size_t kSignalQuarantineOfflineTranscriptMaximumBytes =
    kSignalQuarantineOfflineTranscriptHeaderBytes +
    kSignalQuarantineOfflineReplayTranscriptCapacity *
        kSignalQuarantineOfflineTranscriptEntryBytes;

using SignalQuarantineOfflineTranscriptFrame =
    std::array<std::byte, kSignalQuarantineOfflineTranscriptMaximumBytes>;

struct SignalQuarantineOfflineTranscriptArtifact final {
  SignalQuarantineOfflineReplayTranscriptSummary summary{};
  std::array<SignalQuarantineOfflineReplayTranscriptEntry,
             kSignalQuarantineOfflineReplayTranscriptCapacity>
      entries{};
  std::uint64_t session_config_checksum{};
  std::uint64_t wire_checksum{};
  std::uint32_t maximum_entries{};
  std::uint32_t entry_count{};
};

[[nodiscard]] bool validateSignalQuarantineOfflineTranscriptArtifact(
    const SignalQuarantineOfflineTranscriptArtifact &artifact) noexcept;

enum class SignalQuarantineOfflineTranscriptCodecStatus : std::uint8_t {
  Valid = 0,
  BufferTooSmall = 1,
  InvalidMagic = 2,
  InvalidVersion = 3,
  InvalidHeader = 4,
  InvalidEntrySize = 5,
  CountOutOfRange = 6,
  SizeMismatch = 7,
  ChecksumMismatch = 8,
  SessionRejected = 9,
  ArtifactRejected = 10,
};

struct SignalQuarantineOfflineTranscriptCodecResult final {
  SignalQuarantineOfflineTranscriptCodecStatus status{
      SignalQuarantineOfflineTranscriptCodecStatus::Valid};
  std::size_t bytes{};
  std::size_t entries{};
  std::uint64_t wire_checksum{};

  [[nodiscard]] bool valid() const noexcept {
    return status == SignalQuarantineOfflineTranscriptCodecStatus::Valid;
  }
};

[[nodiscard]] SignalQuarantineOfflineTranscriptCodecResult
encodeSignalQuarantineOfflineTranscript(
    const SignalQuarantineOfflineReplaySession &session,
    SignalQuarantineOfflineTranscriptFrame &output) noexcept;

[[nodiscard]] SignalQuarantineOfflineTranscriptCodecResult
decodeSignalQuarantineOfflineTranscript(
    std::span<const std::byte> input,
    SignalQuarantineOfflineTranscriptArtifact &output) noexcept;

} // namespace kinetic::signal
