#include "kinetic/signal/SignalWireCodec.h"

#include <bit>

namespace kinetic::signal {

namespace {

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

[[nodiscard]] std::uint16_t getU16(const std::byte *input) noexcept {
  return static_cast<std::uint16_t>(
      std::to_integer<std::uint8_t>(input[0]) |
      (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(input[1]))
       << 8U));
}

[[nodiscard]] std::uint32_t getU32(const std::byte *input) noexcept {
  std::uint32_t result = 0U;
  for (std::size_t index = 0U; index < sizeof(result); ++index) {
    result |=
        static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(input[index]))
        << (index * 8U);
  }
  return result;
}

[[nodiscard]] std::uint64_t getU64(const std::byte *input) noexcept {
  std::uint64_t result = 0U;
  for (std::size_t index = 0U; index < sizeof(result); ++index) {
    result |=
        static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(input[index]))
        << (index * 8U);
  }
  return result;
}

[[nodiscard]] std::uint32_t
checksum(const std::span<const std::byte> bytes) noexcept {
  std::uint32_t hash = 2'166'136'261U;
  for (const std::byte byte : bytes) {
    hash ^= std::to_integer<std::uint8_t>(byte);
    hash *= 16'777'619U;
  }
  return hash;
}

} // namespace

SignalWireCodecResult encodeSignalWireFrame(const PublishedSignalRecord &record,
                                            SignalWireFrame &output) noexcept {
  if (!SignalPublisher::verify(record)) {
    return {SignalWireCodecStatus::InvalidNativeRecord, 0U};
  }

  SignalWireFrame staged{};
  putU32(staged.data(), kSignalWireMagic);
  putU16(staged.data() + 4U, kSignalWireVersion);
  putU16(staged.data() + 6U,
         static_cast<std::uint16_t>(kSignalWireHeaderBytes));
  putU16(staged.data() + 8U,
         static_cast<std::uint16_t>(kSignalWirePayloadBytes));
  putU16(staged.data() + 10U, record.schema_version);

  std::byte *payload = staged.data() + kSignalWireHeaderBytes;
  payload[0] = static_cast<std::byte>(record.valid);
  payload[1] = static_cast<std::byte>(record.regime);
  putU32(payload + 4U, record.flags);
  putU64(payload + 8U, record.publication_sequence);
  putU64(payload + 16U, record.kinetic_sequence);
  putU64(payload + 24U, record.signal_plan_generation);
  putU64(payload + 32U, record.pressure_plan_generation);
  putU64(payload + 40U, record.ofi_plan_generation);
  putU64(payload + 48U, record.evaluation_timestamp_ns);
  putU64(payload + 56U, record.output_epoch);
  putU32(payload + 64U, std::bit_cast<std::uint32_t>(record.score));
  putU32(payload + 68U, std::bit_cast<std::uint32_t>(record.confidence));
  putU32(payload + 72U, std::bit_cast<std::uint32_t>(record.pressure));
  putU32(payload + 76U, std::bit_cast<std::uint32_t>(record.raw_pressure));
  putU32(staged.data() + 16U, checksum(std::span<const std::byte>(
                                  payload, kSignalWirePayloadBytes)));

  output = staged;
  return {SignalWireCodecStatus::Valid, output.size()};
}

SignalWireCodecResult
decodeSignalWireFrame(const std::span<const std::byte> input,
                      PublishedSignalRecord &output) noexcept {
  if (input.size() < kSignalWireHeaderBytes) {
    return {SignalWireCodecStatus::BufferTooSmall, input.size()};
  }
  if (input.size() != kSignalWireFrameBytes) {
    return {SignalWireCodecStatus::SizeMismatch, input.size()};
  }
  if (getU32(input.data()) != kSignalWireMagic) {
    return {SignalWireCodecStatus::InvalidMagic, input.size()};
  }
  if (getU16(input.data() + 4U) != kSignalWireVersion) {
    return {SignalWireCodecStatus::InvalidWireVersion, input.size()};
  }
  if (getU16(input.data() + 6U) != kSignalWireHeaderBytes) {
    return {SignalWireCodecStatus::InvalidHeaderSize, input.size()};
  }
  if (getU16(input.data() + 8U) != kSignalWirePayloadBytes) {
    return {SignalWireCodecStatus::InvalidPayloadSize, input.size()};
  }
  if (getU16(input.data() + 10U) != kPublishedSignalSchemaVersion) {
    return {SignalWireCodecStatus::InvalidNativeSchema, input.size()};
  }
  if (getU32(input.data() + 12U) != 0U) {
    return {SignalWireCodecStatus::UnsupportedFrameFlags, input.size()};
  }
  if (getU32(input.data() + 20U) != 0U) {
    return {SignalWireCodecStatus::NonZeroReserved, input.size()};
  }

  const std::byte *payload = input.data() + kSignalWireHeaderBytes;
  if (checksum(std::span<const std::byte>(payload, kSignalWirePayloadBytes)) !=
      getU32(input.data() + 16U)) {
    return {SignalWireCodecStatus::ChecksumMismatch, input.size()};
  }
  if (getU16(payload + 2U) != 0U) {
    return {SignalWireCodecStatus::NonZeroReserved, input.size()};
  }

  PublishedSignalRecord decoded{};
  decoded.valid = std::to_integer<std::uint8_t>(payload[0]);
  decoded.regime = std::to_integer<std::uint8_t>(payload[1]);
  decoded.flags = getU32(payload + 4U);
  decoded.publication_sequence = getU64(payload + 8U);
  decoded.kinetic_sequence = getU64(payload + 16U);
  decoded.signal_plan_generation = getU64(payload + 24U);
  decoded.pressure_plan_generation = getU64(payload + 32U);
  decoded.ofi_plan_generation = getU64(payload + 40U);
  decoded.evaluation_timestamp_ns = getU64(payload + 48U);
  decoded.output_epoch = getU64(payload + 56U);
  decoded.score = std::bit_cast<float>(getU32(payload + 64U));
  decoded.confidence = std::bit_cast<float>(getU32(payload + 68U));
  decoded.pressure = std::bit_cast<float>(getU32(payload + 72U));
  decoded.raw_pressure = std::bit_cast<float>(getU32(payload + 76U));
  decoded.payload_checksum = SignalPublisher::checksum(decoded);
  if (!SignalPublisher::verify(decoded)) {
    return {SignalWireCodecStatus::DecodedRecordRejected, input.size()};
  }

  output = decoded;
  return {SignalWireCodecStatus::Valid, input.size()};
}

std::uint64_t
signalWireFrameFingerprint(const SignalWireFrame &frame) noexcept {
  std::uint64_t hash = 14'695'981'039'346'656'037ULL;
  for (const std::byte byte : frame) {
    hash ^= std::to_integer<std::uint8_t>(byte);
    hash *= 1'099'511'628'211ULL;
  }
  return hash;
}

} // namespace kinetic::signal
