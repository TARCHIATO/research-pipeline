#include "kinetic/signal/UnixDatagramSignalReceiver.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <sys/socket.h>
#include <unistd.h>

namespace {

kinetic::signal::SignalPublicationInput
input(const std::uint64_t sequence) noexcept {
  kinetic::signal::SignalPublicationInput value{};
  value.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  value.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  value.signal.score = 0.25;
  value.signal.confidence = 0.5;
  value.signal.plan_generation = 30U;
  value.signal.pressure_generation = 20U;
  value.signal.kinetic_sequence = sequence;
  value.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  value.pressure.pressure = 0.25;
  value.pressure.raw_pressure = 0.5;
  value.pressure.plan_generation = 20U;
  value.pressure.ofi_generation = 10U;
  value.qualified_signal_generation = 30U;
  value.qualified_pressure_generation = 20U;
  value.qualified_ofi_generation = 10U;
  value.evaluation_timestamp_ns = sequence;
  value.publishable_ready = true;
  return value;
}

kinetic::signal::SignalWireFrame
encode(const kinetic::signal::PublishedSignalRecord &record) noexcept {
  kinetic::signal::SignalWireFrame frame{};
  assert(kinetic::signal::encodeSignalWireFrame(record, frame).valid());
  return frame;
}

void sendBytes(const int descriptor,
               const std::span<const std::byte> bytes) noexcept {
  assert(::send(descriptor, bytes.data(), bytes.size(), 0) ==
         static_cast<ssize_t>(bytes.size()));
}

} // namespace

int main() {
  using namespace kinetic::signal;
  UnixDatagramSignalReceiver receiver{};
  assert(!receiver.replaceDescriptorQuiescent(-1));
  assert(receiver.start().status ==
         UnixDatagramSignalReceiveStatus::NotConfigured);

  int streams[2]{-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_STREAM, 0, streams) == 0);
  assert(!receiver.replaceDescriptorQuiescent(streams[0]));
  (void)::close(streams[0]);
  (void)::close(streams[1]);

  int datagrams[2]{-1, -1};
  assert(::socketpair(AF_UNIX, SOCK_DGRAM, 0, datagrams) == 0);
  assert(receiver.replaceDescriptorQuiescent(datagrams[1]));
  (void)::close(datagrams[1]);
  assert(receiver.counters().kernel_drop_capability_enabled +
             receiver.counters().kernel_drop_capability_unavailable ==
         1U);
  assert(receiver.start().status == UnixDatagramSignalReceiveStatus::Started);
  assert(receiver.pollOne().status == UnixDatagramSignalReceiveStatus::Empty);

  const std::array<std::byte, 3U> short_frame{};
  sendBytes(datagrams[0], short_frame);
  auto result = receiver.pollOne();
  assert(result.status == UnixDatagramSignalReceiveStatus::InvalidDatagramSize);
  assert(result.datagram_bytes == short_frame.size());

  SignalPublisher publisher{};
  const auto first = publisher.publish(input(1U));
  const auto second = publisher.publish(input(2U));
  assert(first.published() && second.published());
  const SignalWireFrame first_frame = encode(first.record);
  const SignalWireFrame second_frame = encode(second.record);
  sendBytes(datagrams[0], first_frame);
  result = receiver.pollOne();
  assert(result.accepted());
  assert(result.record.publication_sequence == 1U);

  SignalWireFrame corrupted = second_frame;
  corrupted.back() ^= std::byte{1U};
  sendBytes(datagrams[0], corrupted);
  result = receiver.pollOne();
  assert(result.status == UnixDatagramSignalReceiveStatus::DecodeRejected);
  assert(result.codec_status == SignalWireCodecStatus::ChecksumMismatch);
  sendBytes(datagrams[0], second_frame);
  assert(receiver.pollOne().accepted());

  assert(publisher.advanceOutputEpochQuiescent());
  const auto third = publisher.publish(input(3U));
  const auto fourth = publisher.publish(input(4U));
  assert(third.published() && fourth.published());
  sendBytes(datagrams[0], encode(third.record));
  result = receiver.pollOne();
  assert(result.status == UnixDatagramSignalReceiveStatus::ResetRequired);
  assert(result.pending_epoch == 2U);
  sendBytes(datagrams[0], encode(fourth.record));
  assert(receiver.pollOne().status ==
         UnixDatagramSignalReceiveStatus::ResetPending);
  result = receiver.acknowledgeReset(2U);
  assert(result.accepted());
  assert(result.record.publication_sequence == 3U);
  assert(receiver.pollOne().accepted());

  const auto fifth = publisher.publish(input(5U));
  assert(fifth.published());
  auto discontinuity = fifth.record;
  ++discontinuity.publication_sequence;
  discontinuity.payload_checksum = SignalPublisher::checksum(discontinuity);
  sendBytes(datagrams[0], encode(discontinuity));
  result = receiver.pollOne();
  assert(result.status == UnixDatagramSignalReceiveStatus::ContinuityRejected);
  assert(result.epoch_status ==
         SignalEpochGateStatus::PublicationDiscontinuity);
  assert(receiver.faulted());
  assert(receiver.stop().status == UnixDatagramSignalReceiveStatus::Stopped);
  assert(receiver.seedContinuityQuiescent(2U, 4U, 4U));
  assert(receiver.start().status == UnixDatagramSignalReceiveStatus::Started);
  sendBytes(datagrams[0], encode(fifth.record));
  assert(receiver.pollOne().accepted());
  assert(receiver.stop().status == UnixDatagramSignalReceiveStatus::Stopped);

  const auto &counters = receiver.counters();
  assert(counters.descriptor_replacement_attempts == 3U);
  assert(counters.descriptor_replacements == 1U);
  assert(counters.invalid_descriptors == 2U);
  assert(counters.starts == 2U);
  assert(counters.stops == 2U);
  assert(counters.accepted == 5U);
  assert(counters.empty == 1U);
  assert(counters.invalid_sizes == 1U);
  assert(counters.decode_rejections == 1U);
  assert(counters.reset_required == 1U);
  assert(counters.reset_pending == 1U);
  assert(counters.continuity_rejections == 1U);
  assert(counters.kernel_overflow_notifications == 0U);
  assert(counters.kernel_dropped_datagrams == 0U);
  assert(counters.reset_acknowledgements == 1U);
  assert(counters.quiescent_seeds == 1U);
  (void)::close(datagrams[0]);
  return 0;
}
