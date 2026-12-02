#include "kinetic/signal/SignalQuarantineArchiveRecord.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace {

kinetic::signal::SignalPublicationInput input() noexcept {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.375;
  value.signal.confidence = 0.625;
  value.signal.plan_generation = 31U;
  value.signal.pressure_generation = 21U;
  value.signal.kinetic_sequence = 4U;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.375;
  value.pressure.raw_pressure = 0.75;
  value.pressure.plan_generation = 21U;
  value.pressure.ofi_generation = 11U;
  value.qualified_signal_generation = 31U;
  value.qualified_pressure_generation = 21U;
  value.qualified_ofi_generation = 11U;
  value.evaluation_timestamp_ns = 6U;
  value.publishable_ready = true;
  return value;
}

void putU16(std::byte *output, const std::uint16_t value) noexcept {
  output[0] = static_cast<std::byte>(value & 0xFFU);
  output[1] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

void putU32(std::byte *output, const std::uint32_t value) noexcept {
  for (std::size_t index = 0U; index < sizeof(value); ++index) {
    output[index] = static_cast<std::byte>((value >> (index * 8U)) & 0xFFU);
  }
}

} // namespace

int main() {
  using namespace kinetic::signal;

  SignalPublisher publisher{};
  const SignalPublicationResult published = publisher.publish(input());
  assert(published.published());
  SignalWireFrame frame{};
  assert(encodeSignalWireFrame(published.record, frame).valid());
  const SignalQuarantineArchiveRequest request =
      makeSignalQuarantineArchiveRequest(5U, 9U, 3U, 2U, 3U, frame);

  SignalQuarantineArchiveRecordBuffer encoded{};
  encoded.fill(std::byte{0x5A});
  SignalQuarantineArchiveRequest invalid_request = request;
  ++invalid_request.checksum;
  assert(
      encodeSignalQuarantineArchiveRecord(invalid_request, frame, 7U, encoded)
          .status == SignalQuarantineArchiveRecordStatus::InvalidRequest);
  assert(encoded.front() == std::byte{0x5A});
  assert(
      encodeSignalQuarantineArchiveRecord(request, frame, 0U, encoded).status ==
      SignalQuarantineArchiveRecordStatus::InvalidArchiveId);
  assert(encoded.front() == std::byte{0x5A});

  const SignalQuarantineArchiveRecordResult encoded_result =
      encodeSignalQuarantineArchiveRecord(request, frame, 7U, encoded);
  assert(encoded_result.valid());
  assert(encoded_result.bytes == kSignalQuarantineArchiveRecordBytes);
  assert(encoded_result.record_checksum != 0U);

  SignalQuarantineArchiveRecord decoded{};
  const SignalQuarantineArchiveRecordResult decoded_result =
      decodeSignalQuarantineArchiveRecord(encoded, decoded);
  assert(decoded_result.valid());
  assert(decoded_result.record_checksum == encoded_result.record_checksum);
  assert(decoded.request.quarantine_sequence == 5U);
  assert(decoded.request.failed_session_id == 9U);
  assert(decoded.request.failed_transport_generation == 3U);
  assert(decoded.request.failed_output_epoch == 2U);
  assert(decoded.request.recovery_output_epoch == 3U);
  assert(decoded.receipt.archive_id == 7U);
  assert(decoded.receipt.durability_token ==
         (encoded_result.record_checksum | 1U));
  assert(decoded.frame == frame);
  assert(
      validateSignalQuarantineArchiveRequest(decoded.request, decoded.frame));
  assert(
      validateSignalQuarantineArchiveReceipt(decoded.request, decoded.receipt));

  SignalQuarantineArchiveRecord preserved = decoded;
  std::array<std::byte, 1U> short_input{};
  assert(decodeSignalQuarantineArchiveRecord(short_input, preserved).status ==
         SignalQuarantineArchiveRecordStatus::SizeMismatch);
  assert(preserved.receipt.archive_id == 7U);

  SignalQuarantineArchiveRecordBuffer changed = encoded;
  changed[0] ^= std::byte{1U};
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::InvalidMagic);
  changed = encoded;
  putU16(changed.data() + 4U, 2U);
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::InvalidRecordVersion);
  changed = encoded;
  putU16(changed.data() + 6U, 95U);
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::InvalidHeaderSize);
  changed = encoded;
  putU32(changed.data() + 8U, 103U);
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::InvalidFrameSize);
  changed = encoded;
  changed[12] = std::byte{1U};
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::NonZeroReserved);
  changed = encoded;
  changed[72] = std::byte{0U};
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::InvalidArchiveId);
  changed = encoded;
  changed.back() ^= std::byte{1U};
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::ChecksumMismatch);
  assert(preserved.receipt.archive_id == 7U);

  SignalWireFrame malformed_frame{};
  const SignalQuarantineArchiveRequest malformed_request =
      makeSignalQuarantineArchiveRequest(6U, 10U, 4U, 3U, 4U, malformed_frame);
  assert(encodeSignalQuarantineArchiveRecord(malformed_request, malformed_frame,
                                             8U, changed)
             .valid());
  assert(decodeSignalQuarantineArchiveRecord(changed, preserved).status ==
         SignalQuarantineArchiveRecordStatus::InvalidSignalFrame);
  assert(preserved.receipt.archive_id == 7U);
  return 0;
}
