#include "kinetic/signal/SignalSessionWireCodec.h"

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

std::uint16_t getU16(const std::byte *input) noexcept {
  return static_cast<std::uint16_t>(
      std::to_integer<std::uint8_t>(input[0]) |
      (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(input[1]))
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

std::uint32_t checksum(const std::span<const std::byte> bytes) noexcept {
  std::uint32_t hash = 2'166'136'261U;
  for (const std::byte byte : bytes) {
    hash ^= std::to_integer<std::uint8_t>(byte);
    hash *= 16'777'619U;
  }
  return hash;
}

void initialize(SignalSessionWireFrame &frame,
                const SignalSessionWireType type) noexcept {
  putU32(frame.data(), kSignalSessionWireMagic);
  putU16(frame.data() + 4U, kSignalSessionProtocolVersion);
  frame[6] = static_cast<std::byte>(type);
  putU16(frame.data() + 8U,
         static_cast<std::uint16_t>(kSignalSessionWireHeaderBytes));
  putU16(frame.data() + 10U,
         static_cast<std::uint16_t>(kSignalSessionWirePayloadBytes));
}

SignalSessionWireCodecResult
validateHeader(const std::span<const std::byte> input,
               const SignalSessionWireType expected) noexcept {
  if (input.size() < kSignalSessionWireHeaderBytes) {
    return {SignalSessionWireCodecStatus::BufferTooSmall, input.size()};
  }
  if (input.size() != kSignalSessionWireFrameBytes) {
    return {SignalSessionWireCodecStatus::SizeMismatch, input.size()};
  }
  if (getU32(input.data()) != kSignalSessionWireMagic) {
    return {SignalSessionWireCodecStatus::InvalidMagic, input.size()};
  }
  if (getU16(input.data() + 4U) != kSignalSessionProtocolVersion) {
    return {SignalSessionWireCodecStatus::InvalidProtocolVersion, input.size()};
  }
  if (std::to_integer<std::uint8_t>(input[6]) !=
      static_cast<std::uint8_t>(expected)) {
    return {SignalSessionWireCodecStatus::UnexpectedMessageType, input.size()};
  }
  if (std::to_integer<std::uint8_t>(input[7]) != 0U) {
    return {SignalSessionWireCodecStatus::UnsupportedFlags, input.size()};
  }
  if (getU16(input.data() + 8U) != kSignalSessionWireHeaderBytes) {
    return {SignalSessionWireCodecStatus::InvalidHeaderSize, input.size()};
  }
  if (getU16(input.data() + 10U) != kSignalSessionWirePayloadBytes) {
    return {SignalSessionWireCodecStatus::InvalidPayloadSize, input.size()};
  }
  const auto payload = input.subspan(kSignalSessionWireHeaderBytes);
  if (getU32(input.data() + 12U) != checksum(payload)) {
    return {SignalSessionWireCodecStatus::PayloadChecksumMismatch,
            input.size()};
  }
  return {SignalSessionWireCodecStatus::Valid, input.size()};
}

bool zeroRange(const std::span<const std::byte> bytes) noexcept {
  for (const std::byte byte : bytes) {
    if (byte != std::byte{}) {
      return false;
    }
  }
  return true;
}

void seal(SignalSessionWireFrame &frame) noexcept {
  putU32(frame.data() + 12U, checksum(std::span<const std::byte>(
                                 frame.data() + kSignalSessionWireHeaderBytes,
                                 kSignalSessionWirePayloadBytes)));
}

} // namespace

SignalSessionWireCodecResult
encodeSignalSessionWire(const SignalSessionOffer &message,
                        SignalSessionWireFrame &output) noexcept {
  if (message.protocol_version != kSignalSessionProtocolVersion ||
      message.wire_version != kSignalWireVersion ||
      message.native_schema != kPublishedSignalSchemaVersion ||
      message.reserved != 0U ||
      message.checksum != signalSessionChecksum(message)) {
    return {SignalSessionWireCodecStatus::InvalidNativeMessage, 0U};
  }
  SignalSessionWireFrame staged{};
  initialize(staged, SignalSessionWireType::Offer);
  std::byte *payload = staged.data() + kSignalSessionWireHeaderBytes;
  putU16(payload, message.wire_version);
  putU16(payload + 2U, message.native_schema);
  putU64(payload + 4U, message.session_id);
  putU64(payload + 12U, message.transport_generation);
  putU64(payload + 20U, message.output_epoch);
  putU64(payload + 28U, message.last_publication_sequence);
  putU64(payload + 36U, message.last_kinetic_sequence);
  putU32(payload + 44U, message.checksum);
  seal(staged);
  output = staged;
  return {SignalSessionWireCodecStatus::Valid, output.size()};
}

SignalSessionWireCodecResult
encodeSignalSessionWire(const SignalSessionAck &message,
                        SignalSessionWireFrame &output) noexcept {
  if (message.protocol_version != kSignalSessionProtocolVersion ||
      message.reserved != 0U ||
      message.checksum != signalSessionChecksum(message)) {
    return {SignalSessionWireCodecStatus::InvalidNativeMessage, 0U};
  }
  SignalSessionWireFrame staged{};
  initialize(staged, SignalSessionWireType::Ack);
  std::byte *payload = staged.data() + kSignalSessionWireHeaderBytes;
  putU64(payload, message.session_id);
  putU64(payload + 8U, message.transport_generation);
  putU32(payload + 16U, message.offer_checksum);
  putU32(payload + 20U, message.checksum);
  seal(staged);
  output = staged;
  return {SignalSessionWireCodecStatus::Valid, output.size()};
}

SignalSessionWireCodecResult
encodeSignalSessionWire(const SignalSessionCommit &message,
                        SignalSessionWireFrame &output) noexcept {
  if (message.protocol_version != kSignalSessionProtocolVersion ||
      message.reserved != 0U ||
      message.checksum != signalSessionChecksum(message)) {
    return {SignalSessionWireCodecStatus::InvalidNativeMessage, 0U};
  }
  SignalSessionWireFrame staged{};
  initialize(staged, SignalSessionWireType::Commit);
  std::byte *payload = staged.data() + kSignalSessionWireHeaderBytes;
  putU64(payload, message.session_id);
  putU64(payload + 8U, message.transport_generation);
  putU32(payload + 16U, message.ack_checksum);
  putU32(payload + 20U, message.checksum);
  seal(staged);
  output = staged;
  return {SignalSessionWireCodecStatus::Valid, output.size()};
}

SignalSessionWireCodecResult
decodeSignalSessionWire(const std::span<const std::byte> input,
                        SignalSessionOffer &output) noexcept {
  const auto header = validateHeader(input, SignalSessionWireType::Offer);
  if (!header.valid()) {
    return header;
  }
  const std::byte *payload = input.data() + kSignalSessionWireHeaderBytes;
  SignalSessionOffer decoded{};
  decoded.wire_version = getU16(payload);
  decoded.native_schema = getU16(payload + 2U);
  decoded.session_id = getU64(payload + 4U);
  decoded.transport_generation = getU64(payload + 12U);
  decoded.output_epoch = getU64(payload + 20U);
  decoded.last_publication_sequence = getU64(payload + 28U);
  decoded.last_kinetic_sequence = getU64(payload + 36U);
  decoded.checksum = getU32(payload + 44U);
  if (decoded.wire_version != kSignalWireVersion ||
      decoded.native_schema != kPublishedSignalSchemaVersion) {
    return {SignalSessionWireCodecStatus::ContractMismatch, input.size()};
  }
  if (decoded.checksum != signalSessionChecksum(decoded)) {
    return {SignalSessionWireCodecStatus::SemanticChecksumMismatch,
            input.size()};
  }
  output = decoded;
  return header;
}

SignalSessionWireCodecResult
decodeSignalSessionWire(const std::span<const std::byte> input,
                        SignalSessionAck &output) noexcept {
  const auto header = validateHeader(input, SignalSessionWireType::Ack);
  if (!header.valid()) {
    return header;
  }
  const auto payload = input.subspan(kSignalSessionWireHeaderBytes);
  if (!zeroRange(payload.subspan(24U))) {
    return {SignalSessionWireCodecStatus::NonZeroReserved, input.size()};
  }
  SignalSessionAck decoded{};
  decoded.session_id = getU64(payload.data());
  decoded.transport_generation = getU64(payload.data() + 8U);
  decoded.offer_checksum = getU32(payload.data() + 16U);
  decoded.checksum = getU32(payload.data() + 20U);
  if (decoded.checksum != signalSessionChecksum(decoded)) {
    return {SignalSessionWireCodecStatus::SemanticChecksumMismatch,
            input.size()};
  }
  output = decoded;
  return header;
}

SignalSessionWireCodecResult
decodeSignalSessionWire(const std::span<const std::byte> input,
                        SignalSessionCommit &output) noexcept {
  const auto header = validateHeader(input, SignalSessionWireType::Commit);
  if (!header.valid()) {
    return header;
  }
  const auto payload = input.subspan(kSignalSessionWireHeaderBytes);
  if (!zeroRange(payload.subspan(24U))) {
    return {SignalSessionWireCodecStatus::NonZeroReserved, input.size()};
  }
  SignalSessionCommit decoded{};
  decoded.session_id = getU64(payload.data());
  decoded.transport_generation = getU64(payload.data() + 8U);
  decoded.ack_checksum = getU32(payload.data() + 16U);
  decoded.checksum = getU32(payload.data() + 20U);
  if (decoded.checksum != signalSessionChecksum(decoded)) {
    return {SignalSessionWireCodecStatus::SemanticChecksumMismatch,
            input.size()};
  }
  output = decoded;
  return header;
}

} // namespace kinetic::signal
