#include "kinetic/signal/PosixSignalQuarantineArchive.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

kinetic::signal::SignalPublicationInput input() noexcept {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::AskDominant;
  value.signal.score = -0.25;
  value.signal.confidence = 0.75;
  value.signal.plan_generation = 30U;
  value.signal.pressure_generation = 20U;
  value.signal.kinetic_sequence = 3U;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = -0.25;
  value.pressure.raw_pressure = -0.5;
  value.pressure.plan_generation = 20U;
  value.pressure.ofi_generation = 10U;
  value.qualified_signal_generation = 30U;
  value.qualified_pressure_generation = 20U;
  value.qualified_ofi_generation = 10U;
  value.evaluation_timestamp_ns = 5U;
  value.publishable_ready = true;
  return value;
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

} // namespace

int main() {
  using namespace kinetic::signal;

  SignalPublisher publisher{};
  const auto published = publisher.publish(input());
  assert(published.published());
  SignalWireFrame frame{};
  assert(encodeSignalWireFrame(published.record, frame).valid());
  const SignalQuarantineArchiveRequest request =
      makeSignalQuarantineArchiveRequest(1U, 7U, 2U, 1U, 2U, frame);

  char path[] = "/private/tmp/kinetic-lob-archive-XXXXXX";
  const int descriptor = ::mkstemp(path);
  assert(descriptor >= 0);
  PosixSignalQuarantineArchive archive{};
  assert(!archive.replaceDescriptorQuiescent(descriptor));
  const int flags = ::fcntl(descriptor, F_GETFL, 0);
  assert(flags >= 0);
  assert(::fcntl(descriptor, F_SETFL, flags | O_APPEND) == 0);
  assert(archive.replaceDescriptorQuiescent(descriptor));
  assert(archive.generation() == 1U);
  assert(archive.nextArchiveId() == 1U);

  SignalQuarantineArchiveRequest invalid = request;
  ++invalid.checksum;
  assert(archive.persist(invalid, frame).status ==
         PosixSignalQuarantineArchiveStatus::InvalidRequest);
  struct stat metadata{};
  assert(::fstat(descriptor, &metadata) == 0);
  assert(metadata.st_size == 0);

  const PosixSignalQuarantineArchiveResult first =
      archive.persist(request, frame);
  assert(first.persisted());
  assert(first.record_bytes == kSignalQuarantineArchiveRecordBytes);
  assert(first.receipt.archive_id == 1U);
  assert(validateSignalQuarantineArchiveReceipt(request, first.receipt));
  assert(archive.nextArchiveId() == 2U);
  assert(::fstat(descriptor, &metadata) == 0);
  assert(static_cast<std::size_t>(metadata.st_size) ==
         kSignalQuarantineArchiveRecordBytes);

  std::array<std::byte, kSignalQuarantineArchiveRecordBytes> stored{};
  assert(::pread(descriptor, stored.data(), stored.size(), 0) ==
         static_cast<ssize_t>(stored.size()));
  assert(getU32(stored.data()) == kSignalQuarantineArchiveRecordMagic);
  assert(std::memcmp(stored.data() + kSignalQuarantineArchiveRecordHeaderBytes,
                     frame.data(), frame.size()) == 0);
  SignalQuarantineArchiveRecord decoded{};
  const SignalQuarantineArchiveRecordResult decoded_result =
      decodeSignalQuarantineArchiveRecord(stored, decoded);
  assert(decoded_result.valid());
  assert(decoded.request.quarantine_sequence == 1U);
  assert(decoded.receipt.archive_id == first.receipt.archive_id);
  assert(decoded.receipt.durability_token == first.receipt.durability_token);
  assert(decoded.frame == frame);

  const SignalQuarantineArchiveRequest second_request =
      makeSignalQuarantineArchiveRequest(2U, 8U, 3U, 2U, 3U, frame);
  const auto second = archive.persist(second_request, frame);
  assert(second.persisted());
  assert(second.receipt.archive_id == 2U);
  assert(
      validateSignalQuarantineArchiveReceipt(second_request, second.receipt));
  assert(::fstat(descriptor, &metadata) == 0);
  assert(static_cast<std::size_t>(metadata.st_size) ==
         2U * kSignalQuarantineArchiveRecordBytes);
  assert(archive.counters().persisted == 2U);
  assert(archive.counters().invalid_requests == 1U);

  assert(archive.closeQuiescent());
  assert(::close(descriptor) == 0);
  assert(::unlink(path) == 0);
  return 0;
}
