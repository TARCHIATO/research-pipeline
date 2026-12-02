#include "kinetic/signal/SignalQuarantineArchiveRecord.h"

#include <cstring>

namespace kinetic::signal {
namespace {

constexpr std::size_t kRecordChecksumOffset = 80U;
constexpr std::size_t kRecordChecksumBytes = sizeof(std::uint64_t);

void putU16(std::byte *output, const std::uint16_t value) noexcept {
  output[0] = static_cast<std::byte>(value & 0xFFU);
  output[1] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void putU32(std::byte *output, const std::uint32_t value) noexcept {
  for (std::size_t index = 0U; index < sizeof(value); ++index) {
    output[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

void putU64(std::byte *output, const std::uint64_t value) noexcept {
  for (std::size_t index = 0U; index < sizeof(value); ++index) {
    output[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

std::uint16_t getU16(const std::byte *input) noexcept {
  return static_cast<std::uint16_t>(
      std::to_integer<std::uint8_t>(input[0]) |
      static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(input[1])
                                 << 8U));
}

std::uint32_t getU32(const std::byte *input) noexcept {
  std::uint32_t value = 0U;
  for (std::size_t index = 0U; index < sizeof(value); ++index) {
    value |=
        static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(input[index]))
        << (index * 8U);
  }
  return value;
}

std::uint64_t getU64(const std::byte *input) noexcept {
  std::uint64_t value = 0U;
  for (std::size_t index = 0U; index < sizeof(value); ++index) {
    value |=
        static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(input[index]))
        << (index * 8U);
  }
  return value;
}

std::uint64_t recordChecksum(const std::span<const std::byte> bytes) noexcept {
  std::uint64_t hash = 14'695'981'039'346'656'037ULL;
  for (std::size_t index = 0U; index < bytes.size(); ++index) {
    const bool checksum_byte =
        index >= kRecordChecksumOffset &&
        index < kRecordChecksumOffset + kRecordChecksumBytes;
    hash ^= checksum_byte ? 0U : std::to_integer<std::uint8_t>(bytes[index]);
    hash *= 1'099'511'628'211ULL;
  }
  return hash;
}

bool allZero(const std::span<const std::byte> bytes) noexcept {
  for (const std::byte byte : bytes) {
    if (byte != std::byte{0}) {
      return false;
    }
  }
  return true;
}

SignalQuarantineArchiveRecordResult
result(const SignalQuarantineArchiveRecordStatus status,
       const std::size_t bytes = 0U,
       const std::uint64_t checksum = 0U) noexcept {
  return {status, bytes, checksum};
}

} // namespace

SignalQuarantineArchiveRecordResult encodeSignalQuarantineArchiveRecord(
    const SignalQuarantineArchiveRequest &request, const SignalWireFrame &frame,
    const std::uint64_t archive_id,
    SignalQuarantineArchiveRecordBuffer &output) noexcept {
  if (!validateSignalQuarantineArchiveRequest(request, frame)) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidRequest);
  }
  if (archive_id == 0U) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidArchiveId);
  }

  SignalQuarantineArchiveRecordBuffer candidate{};
  putU32(candidate.data(), kSignalQuarantineArchiveRecordMagic);
  putU16(candidate.data() + 4U, kSignalQuarantineArchiveRecordVersion);
  putU16(candidate.data() + 6U,
         static_cast<std::uint16_t>(kSignalQuarantineArchiveRecordHeaderBytes));
  putU32(candidate.data() + 8U,
         static_cast<std::uint32_t>(kSignalWireFrameBytes));
  putU64(candidate.data() + 16U, request.quarantine_sequence);
  putU64(candidate.data() + 24U, request.failed_session_id);
  putU64(candidate.data() + 32U, request.failed_transport_generation);
  putU64(candidate.data() + 40U, request.failed_output_epoch);
  putU64(candidate.data() + 48U, request.recovery_output_epoch);
  putU64(candidate.data() + 56U, request.frame_fingerprint);
  putU32(candidate.data() + 64U, request.checksum);
  putU64(candidate.data() + 72U, archive_id);
  std::memcpy(candidate.data() + kSignalQuarantineArchiveRecordHeaderBytes,
              frame.data(), frame.size());
  const std::uint64_t checksum = recordChecksum(candidate);
  putU64(candidate.data() + kRecordChecksumOffset, checksum);
  output = candidate;
  return result(SignalQuarantineArchiveRecordStatus::Valid, candidate.size(),
                checksum);
}

SignalQuarantineArchiveRecordResult decodeSignalQuarantineArchiveRecord(
    const std::span<const std::byte> input,
    SignalQuarantineArchiveRecord &output) noexcept {
  if (input.size() != kSignalQuarantineArchiveRecordBytes) {
    return result(SignalQuarantineArchiveRecordStatus::SizeMismatch);
  }
  if (getU32(input.data()) != kSignalQuarantineArchiveRecordMagic) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidMagic);
  }
  if (getU16(input.data() + 4U) != kSignalQuarantineArchiveRecordVersion) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidRecordVersion);
  }
  if (getU16(input.data() + 6U) != kSignalQuarantineArchiveRecordHeaderBytes) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidHeaderSize);
  }
  if (getU32(input.data() + 8U) != kSignalWireFrameBytes) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidFrameSize);
  }
  if (!allZero(input.subspan(12U, 4U)) || !allZero(input.subspan(68U, 4U)) ||
      !allZero(input.subspan(88U, 8U))) {
    return result(SignalQuarantineArchiveRecordStatus::NonZeroReserved);
  }

  const std::uint64_t archive_id = getU64(input.data() + 72U);
  if (archive_id == 0U) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidArchiveId);
  }
  const std::uint64_t stored_checksum =
      getU64(input.data() + kRecordChecksumOffset);
  if (stored_checksum != recordChecksum(input)) {
    return result(SignalQuarantineArchiveRecordStatus::ChecksumMismatch);
  }

  SignalQuarantineArchiveRecord candidate{};
  candidate.request.quarantine_sequence = getU64(input.data() + 16U);
  candidate.request.failed_session_id = getU64(input.data() + 24U);
  candidate.request.failed_transport_generation = getU64(input.data() + 32U);
  candidate.request.failed_output_epoch = getU64(input.data() + 40U);
  candidate.request.recovery_output_epoch = getU64(input.data() + 48U);
  candidate.request.frame_fingerprint = getU64(input.data() + 56U);
  candidate.request.checksum = getU32(input.data() + 64U);
  std::memcpy(candidate.frame.data(),
              input.data() + kSignalQuarantineArchiveRecordHeaderBytes,
              candidate.frame.size());
  if (!validateSignalQuarantineArchiveRequest(candidate.request,
                                              candidate.frame)) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidRequest);
  }
  PublishedSignalRecord native_record{};
  if (!decodeSignalWireFrame(candidate.frame, native_record).valid()) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidSignalFrame);
  }
  candidate.record_checksum = stored_checksum;
  candidate.receipt = makeSignalQuarantineArchiveReceipt(
      candidate.request, archive_id, stored_checksum | 1U);
  if (!validateSignalQuarantineArchiveReceipt(candidate.request,
                                              candidate.receipt)) {
    return result(SignalQuarantineArchiveRecordStatus::InvalidReceipt);
  }
  output = candidate;
  return result(SignalQuarantineArchiveRecordStatus::Valid, input.size(),
                stored_checksum);
}

} // namespace kinetic::signal
