#include "kinetic/signal/SignalQuarantineArchive.h"

#include <cassert>
#include <cstddef>
#include <cstdint>

namespace {

kinetic::signal::SignalPublicationInput input() noexcept {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.25;
  value.signal.confidence = 0.5;
  value.signal.plan_generation = 30U;
  value.signal.pressure_generation = 20U;
  value.signal.kinetic_sequence = 7U;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.25;
  value.pressure.raw_pressure = 0.5;
  value.pressure.plan_generation = 20U;
  value.pressure.ofi_generation = 10U;
  value.qualified_signal_generation = 30U;
  value.qualified_pressure_generation = 20U;
  value.qualified_ofi_generation = 10U;
  value.evaluation_timestamp_ns = 11U;
  value.publishable_ready = true;
  return value;
}

} // namespace

int main() {
  using namespace kinetic::signal;

  SignalPublisher publisher{};
  const SignalPublicationResult published = publisher.publish(input());
  assert(published.published());
  SignalWireFrame frame{};
  assert(encodeSignalWireFrame(published.record, frame).valid());

  const std::uint64_t fingerprint = signalWireFrameFingerprint(frame);
  SignalWireFrame changed = frame;
  changed[changed.size() - 1U] ^= std::byte{0x01U};
  assert(signalWireFrameFingerprint(changed) != fingerprint);

  const SignalQuarantineArchiveRequest request =
      makeSignalQuarantineArchiveRequest(1U, 9U, 4U, 1U, 2U, frame);
  assert(request.frame_fingerprint == fingerprint);
  assert(validateSignalQuarantineArchiveRequest(request, frame));
  assert(!validateSignalQuarantineArchiveRequest(request, changed));

  SignalQuarantineArchiveRequest bad_request = request;
  bad_request.quarantine_sequence = 0U;
  assert(!validateSignalQuarantineArchiveRequest(bad_request, frame));
  bad_request = request;
  bad_request.recovery_output_epoch = 3U;
  bad_request.checksum = signalQuarantineArchiveChecksum(bad_request);
  assert(!validateSignalQuarantineArchiveRequest(bad_request, frame));
  bad_request = request;
  bad_request.failed_session_id = 10U;
  assert(!validateSignalQuarantineArchiveRequest(bad_request, frame));

  const SignalQuarantineArchiveReceipt receipt =
      makeSignalQuarantineArchiveReceipt(request, 12U, 99U);
  assert(validateSignalQuarantineArchiveReceipt(request, receipt));

  SignalQuarantineArchiveReceipt bad_receipt = receipt;
  bad_receipt.archive_id = 0U;
  bad_receipt.checksum = signalQuarantineArchiveChecksum(bad_receipt);
  assert(!validateSignalQuarantineArchiveReceipt(request, bad_receipt));
  bad_receipt = receipt;
  bad_receipt.durability_token = 0U;
  bad_receipt.checksum = signalQuarantineArchiveChecksum(bad_receipt);
  assert(!validateSignalQuarantineArchiveReceipt(request, bad_receipt));
  bad_receipt = receipt;
  ++bad_receipt.committed_bytes;
  bad_receipt.checksum = signalQuarantineArchiveChecksum(bad_receipt);
  assert(!validateSignalQuarantineArchiveReceipt(request, bad_receipt));
  bad_receipt = receipt;
  ++bad_receipt.frame_fingerprint;
  bad_receipt.checksum = signalQuarantineArchiveChecksum(bad_receipt);
  assert(!validateSignalQuarantineArchiveReceipt(request, bad_receipt));
  bad_receipt = receipt;
  ++bad_receipt.request_checksum;
  bad_receipt.checksum = signalQuarantineArchiveChecksum(bad_receipt);
  assert(!validateSignalQuarantineArchiveReceipt(request, bad_receipt));
  bad_receipt = receipt;
  ++bad_receipt.checksum;
  assert(!validateSignalQuarantineArchiveReceipt(request, bad_receipt));
  return 0;
}
