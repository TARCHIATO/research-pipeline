#include "kinetic/signal/SignalWireCodec.h"

#include <cassert>
#include <span>

namespace {

kinetic::signal::PublishedSignalRecord makeRecord() noexcept {
  kinetic::signal::SignalPublicationInput input{};
  input.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  input.signal.regime = kinetic::signal::PressureRegime::AskDominant;
  input.signal.previous_regime = kinetic::signal::PressureRegime::Neutral;
  input.signal.score = -0.75;
  input.signal.confidence = 0.625;
  input.signal.plan_generation = 31U;
  input.signal.pressure_generation = 21U;
  input.signal.kinetic_sequence = 987U;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = -0.75;
  input.pressure.raw_pressure = -1.25;
  input.pressure.clipped = true;
  input.pressure.plan_generation = 21U;
  input.pressure.ofi_generation = 11U;
  input.qualified_signal_generation = 31U;
  input.qualified_pressure_generation = 21U;
  input.qualified_ofi_generation = 11U;
  input.evaluation_timestamp_ns = 123'456U;
  input.publishable_ready = true;
  kinetic::signal::SignalPublisher publisher{};
  assert(publisher.advanceOutputEpochQuiescent());
  const auto result = publisher.publish(input);
  assert(result.published());
  return result.record;
}

void setU16(kinetic::signal::SignalWireFrame &frame, const std::size_t offset,
            const std::uint16_t value) noexcept {
  frame[offset] = static_cast<std::byte>(value & 0xFFU);
  frame[offset + 1U] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void setU32(kinetic::signal::SignalWireFrame &frame, const std::size_t offset,
            const std::uint32_t value) noexcept {
  for (std::size_t index = 0U; index < 4U; ++index) {
    frame[offset + index] =
        static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

std::uint32_t
payloadChecksum(const kinetic::signal::SignalWireFrame &frame) noexcept {
  std::uint32_t hash = 2'166'136'261U;
  for (std::size_t index = kinetic::signal::kSignalWireHeaderBytes;
       index < frame.size(); ++index) {
    hash ^= std::to_integer<std::uint8_t>(frame[index]);
    hash *= 16'777'619U;
  }
  return hash;
}

} // namespace

int main() {
  using namespace kinetic::signal;
  static_assert(kSignalWireFrameBytes == 104U);
  const PublishedSignalRecord source = makeRecord();
  SignalWireFrame frame{};
  const auto encoded = encodeSignalWireFrame(source, frame);
  assert(encoded.valid());
  assert(encoded.bytes == kSignalWireFrameBytes);

  PublishedSignalRecord decoded{};
  const auto roundtrip = decodeSignalWireFrame(frame, decoded);
  assert(roundtrip.valid());
  assert(roundtrip.bytes == frame.size());
  assert(SignalPublisher::verify(decoded));
  assert(decoded.publication_sequence == source.publication_sequence);
  assert(decoded.kinetic_sequence == source.kinetic_sequence);
  assert(decoded.signal_plan_generation == source.signal_plan_generation);
  assert(decoded.pressure_plan_generation == source.pressure_plan_generation);
  assert(decoded.ofi_plan_generation == source.ofi_plan_generation);
  assert(decoded.evaluation_timestamp_ns == source.evaluation_timestamp_ns);
  assert(decoded.output_epoch == source.output_epoch);
  assert(decoded.regime == source.regime);
  assert(decoded.flags == source.flags);
  assert(decoded.score == source.score);
  assert(decoded.confidence == source.confidence);
  assert(decoded.pressure == source.pressure);
  assert(decoded.raw_pressure == source.raw_pressure);
  assert(decoded.payload_checksum == source.payload_checksum);

  PublishedSignalRecord invalid = source;
  invalid.payload_checksum ^= 1U;
  SignalWireFrame untouched{};
  untouched.fill(std::byte{0xA5});
  const SignalWireFrame expected_untouched = untouched;
  assert(encodeSignalWireFrame(invalid, untouched).status ==
         SignalWireCodecStatus::InvalidNativeRecord);
  assert(untouched == expected_untouched);

  PublishedSignalRecord sentinel = source;
  sentinel.kinetic_sequence = 555U;
  const PublishedSignalRecord expected_sentinel = sentinel;
  assert(decodeSignalWireFrame(std::span<const std::byte>(frame.data(), 8U),
                               sentinel)
             .status == SignalWireCodecStatus::BufferTooSmall);
  assert(sentinel.kinetic_sequence == expected_sentinel.kinetic_sequence);

  std::array<std::byte, kSignalWireFrameBytes + 1U> oversized{};
  assert(decodeSignalWireFrame(oversized, sentinel).status ==
         SignalWireCodecStatus::SizeMismatch);

  auto malformed = frame;
  malformed[0] ^= std::byte{1};
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::InvalidMagic);
  malformed = frame;
  setU16(malformed, 4U, 2U);
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::InvalidWireVersion);
  malformed = frame;
  setU16(malformed, 6U, 16U);
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::InvalidHeaderSize);
  malformed = frame;
  setU16(malformed, 8U, 72U);
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::InvalidPayloadSize);
  malformed = frame;
  setU16(malformed, 10U, 99U);
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::InvalidNativeSchema);
  malformed = frame;
  setU32(malformed, 12U, 1U);
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::UnsupportedFrameFlags);
  malformed = frame;
  setU32(malformed, 20U, 1U);
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::NonZeroReserved);
  malformed = frame;
  malformed[kSignalWireHeaderBytes + 2U] = std::byte{1};
  setU32(malformed, 16U, payloadChecksum(malformed));
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::NonZeroReserved);
  malformed = frame;
  malformed[kSignalWireHeaderBytes] = std::byte{0};
  setU32(malformed, 16U, payloadChecksum(malformed));
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::DecodedRecordRejected);
  malformed = frame;
  malformed[kSignalWireHeaderBytes + 2U] = std::byte{1};
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::ChecksumMismatch);
  malformed = frame;
  malformed.back() ^= std::byte{1};
  assert(decodeSignalWireFrame(malformed, sentinel).status ==
         SignalWireCodecStatus::ChecksumMismatch);
  assert(sentinel.kinetic_sequence == expected_sentinel.kinetic_sequence);
  return 0;
}
