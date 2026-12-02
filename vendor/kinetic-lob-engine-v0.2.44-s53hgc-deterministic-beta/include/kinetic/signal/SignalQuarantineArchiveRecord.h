#pragma once

#include "kinetic/signal/SignalQuarantineArchive.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::signal {

inline constexpr std::uint32_t kSignalQuarantineArchiveRecordMagic =
    0x4B514152U;
inline constexpr std::uint16_t kSignalQuarantineArchiveRecordVersion = 1U;
inline constexpr std::size_t kSignalQuarantineArchiveRecordHeaderBytes = 96U;
inline constexpr std::size_t kSignalQuarantineArchiveRecordBytes =
    kSignalQuarantineArchiveRecordHeaderBytes + kSignalWireFrameBytes;

using SignalQuarantineArchiveRecordBuffer =
    std::array<std::byte, kSignalQuarantineArchiveRecordBytes>;

enum class SignalQuarantineArchiveRecordStatus : std::uint8_t {
  Valid = 0,
  InvalidRequest = 1,
  InvalidArchiveId = 2,
  SizeMismatch = 3,
  InvalidMagic = 4,
  InvalidRecordVersion = 5,
  InvalidHeaderSize = 6,
  InvalidFrameSize = 7,
  NonZeroReserved = 8,
  ChecksumMismatch = 9,
  InvalidSignalFrame = 10,
  InvalidReceipt = 11,
};

struct SignalQuarantineArchiveRecordResult final {
  SignalQuarantineArchiveRecordStatus status{
      SignalQuarantineArchiveRecordStatus::InvalidRequest};
  std::size_t bytes{};
  std::uint64_t record_checksum{};

  [[nodiscard]] bool valid() const noexcept {
    return status == SignalQuarantineArchiveRecordStatus::Valid;
  }
};

struct SignalQuarantineArchiveRecord final {
  SignalQuarantineArchiveRequest request{};
  SignalQuarantineArchiveReceipt receipt{};
  SignalWireFrame frame{};
  std::uint64_t record_checksum{};
};

[[nodiscard]] SignalQuarantineArchiveRecordResult
encodeSignalQuarantineArchiveRecord(
    const SignalQuarantineArchiveRequest &request, const SignalWireFrame &frame,
    std::uint64_t archive_id,
    SignalQuarantineArchiveRecordBuffer &output) noexcept;

[[nodiscard]] SignalQuarantineArchiveRecordResult
decodeSignalQuarantineArchiveRecord(
    std::span<const std::byte> input,
    SignalQuarantineArchiveRecord &output) noexcept;

} // namespace kinetic::signal
