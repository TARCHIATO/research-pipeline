#include "kinetic/signal/UnixDatagramSignalEndpoint.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using InputQueue = kinetic::signal::BoundedSignalPublicationQueue<64U>;
using Adapter = kinetic::signal::SignalWireAdapter<64U>;
constexpr std::size_t kWarmup = 20U;
constexpr std::size_t kSamples = 300U;
constexpr std::size_t kBatchSize = 16U;
constexpr std::size_t kOperations = (kWarmup + kSamples) * kBatchSize;

struct Distribution final {
  std::array<std::uint64_t, kSamples> samples{};

  void sort() noexcept { std::sort(samples.begin(), samples.end()); }

  [[nodiscard]] std::uint64_t quantile(const double fraction) const noexcept {
    return samples[static_cast<std::size_t>(
        fraction * static_cast<double>(kSamples - 1U))];
  }
};

struct SocketPair final {
  std::array<int, 2U> descriptors{-1, -1};

  SocketPair() noexcept {
    if (::socketpair(AF_UNIX, SOCK_DGRAM, 0, descriptors.data()) != 0) {
      descriptors = {-1, -1};
    }
  }

  SocketPair(const SocketPair &) = delete;
  SocketPair &operator=(const SocketPair &) = delete;

  ~SocketPair() noexcept {
    for (const int descriptor : descriptors) {
      if (descriptor >= 0) {
        (void)::close(descriptor);
      }
    }
  }

  [[nodiscard]] bool valid() const noexcept {
    return descriptors[0] >= 0 && descriptors[1] >= 0;
  }
};

template <typename Function>
std::uint64_t measureBatch(Function &&function) noexcept {
  const auto started = Clock::now();
  function();
  return static_cast<std::uint64_t>(
             std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                                  started)
                 .count()) /
         kBatchSize;
}

kinetic::signal::SignalPublicationInput
publicationInput(const std::uint64_t sequence) noexcept {
  kinetic::signal::SignalPublicationInput input{};
  input.signal.status = kinetic::signal::PressureSignalStatus::Applied;
  input.signal.regime = kinetic::signal::PressureRegime::BidDominant;
  input.signal.score = 0.375;
  input.signal.confidence = 0.625;
  input.signal.plan_generation = 30U;
  input.signal.pressure_generation = 20U;
  input.signal.kinetic_sequence = sequence;
  input.pressure.status =
      kinetic::features::MultiHorizonPressureStatus::Applied;
  input.pressure.pressure = 0.375;
  input.pressure.raw_pressure = 0.5;
  input.pressure.plan_generation = 20U;
  input.pressure.ofi_generation = 10U;
  input.qualified_signal_generation = 30U;
  input.qualified_pressure_generation = 20U;
  input.qualified_ofi_generation = 10U;
  input.evaluation_timestamp_ns = sequence;
  input.publishable_ready = true;
  return input;
}

std::vector<kinetic::signal::PublishedSignalRecord> makeRecords(bool &valid) {
  std::vector<kinetic::signal::PublishedSignalRecord> records{};
  records.reserve(kOperations);
  kinetic::signal::SignalPublisher publisher{};
  for (std::uint64_t sequence = 1U; sequence <= kOperations; ++sequence) {
    const auto published = publisher.publish(publicationInput(sequence));
    valid = valid && published.published();
    records.push_back(published.record);
  }
  return records;
}

kinetic::signal::SignalWireFrame
makeFrame(const kinetic::signal::PublishedSignalRecord &record,
          bool &valid) noexcept {
  kinetic::signal::SignalWireFrame frame{};
  valid =
      valid && kinetic::signal::encodeSignalWireFrame(record, frame).valid();
  return frame;
}

bool receiveFrame(const int descriptor,
                  kinetic::signal::SignalWireFrame &frame) noexcept {
  const ssize_t received =
      ::recv(descriptor, frame.data(), frame.size(), MSG_DONTWAIT);
  return received == static_cast<ssize_t>(frame.size());
}

bool rawSend(const int descriptor,
             const kinetic::signal::SignalWireFrame &frame) noexcept {
  int flags = MSG_DONTWAIT;
#ifdef MSG_NOSIGNAL
  flags |= MSG_NOSIGNAL;
#endif
  return ::send(descriptor, frame.data(), frame.size(), flags) ==
         static_cast<ssize_t>(frame.size());
}

void receiveBatch(const int descriptor, bool &valid,
                  std::uint64_t &sink) noexcept {
  for (std::size_t index = 0U; index < kBatchSize; ++index) {
    kinetic::signal::SignalWireFrame frame{};
    valid = valid && receiveFrame(descriptor, frame);
    sink += std::to_integer<std::uint8_t>(frame.back());
  }
}

Distribution
benchmarkEndpointSend(kinetic::signal::SignalTransportEndpoint endpoint,
                      const int receiver,
                      const kinetic::signal::SignalWireFrame &frame,
                      bool &valid, std::uint64_t &sink) noexcept {
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      valid = valid && endpoint.try_send(endpoint.context, frame) ==
                           kinetic::signal::SignalTransportSendStatus::Sent;
    }
  };
  for (std::size_t index = 0U; index < kWarmup; ++index) {
    batch();
    receiveBatch(receiver, valid, sink);
  }
  Distribution result{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    result.samples[sample] = measureBatch(batch);
    receiveBatch(receiver, valid, sink);
  }
  result.sort();
  return result;
}

void prepareWireBatch(
    InputQueue &input, Adapter &adapter,
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    std::size_t &offset, bool &valid) noexcept {
  for (std::size_t index = 0U; index < kBatchSize; ++index) {
    valid = valid && input.tryEnqueue(records[offset++]).enqueued();
    valid = valid && adapter.poll(input).forwarded();
  }
}

Distribution benchmarkPumpSend(
    kinetic::signal::SignalTransportPump &pump, Adapter &adapter,
    InputQueue &input, const int receiver,
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  std::size_t offset = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      valid = valid && pump.pumpOne(adapter).sent();
    }
  };
  for (std::size_t index = 0U; index < kWarmup; ++index) {
    prepareWireBatch(input, adapter, records, offset, valid);
    batch();
    receiveBatch(receiver, valid, sink);
  }
  Distribution result{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    prepareWireBatch(input, adapter, records, offset, valid);
    result.samples[sample] = measureBatch(batch);
    receiveBatch(receiver, valid, sink);
  }
  result.sort();
  return result;
}

Distribution benchmarkReceive(const int sender, const int receiver,
                              const kinetic::signal::SignalWireFrame &frame,
                              const bool decode, bool &valid,
                              std::uint64_t &sink) noexcept {
  const auto prepare = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      valid = valid && rawSend(sender, frame);
    }
  };
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      kinetic::signal::SignalWireFrame received{};
      valid = valid && receiveFrame(receiver, received);
      if (decode) {
        kinetic::signal::PublishedSignalRecord record{};
        valid = valid && kinetic::signal::decodeSignalWireFrame(
                             std::span<const std::byte>(received), record)
                             .valid();
        sink += record.payload_checksum;
      } else {
        sink += std::to_integer<std::uint8_t>(received.back());
      }
    }
  };
  for (std::size_t index = 0U; index < kWarmup; ++index) {
    prepare();
    batch();
  }
  Distribution result{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    prepare();
    result.samples[sample] = measureBatch(batch);
  }
  result.sort();
  return result;
}

Distribution
benchmarkBackpressure(kinetic::signal::SignalTransportEndpoint endpoint,
                      const int receiver,
                      const kinetic::signal::SignalWireFrame &frame,
                      bool &valid, std::uint64_t &sink) noexcept {
  kinetic::signal::SignalTransportSendStatus status{};
  std::size_t sent = 0U;
  do {
    status = endpoint.try_send(endpoint.context, frame);
    if (status == kinetic::signal::SignalTransportSendStatus::Sent) {
      ++sent;
    }
  } while (status == kinetic::signal::SignalTransportSendStatus::Sent &&
           sent < 1'000'000U);
  valid = valid &&
          status == kinetic::signal::SignalTransportSendStatus::Backpressure;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto retry = endpoint.try_send(endpoint.context, frame);
      valid = valid &&
              retry == kinetic::signal::SignalTransportSendStatus::Backpressure;
      sink += static_cast<std::uint8_t>(retry);
    }
  };
  for (std::size_t index = 0U; index < kWarmup; ++index) {
    batch();
  }
  Distribution result{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    result.samples[sample] = measureBatch(batch);
  }
  result.sort();
  kinetic::signal::SignalWireFrame discarded{};
  while (receiveFrame(receiver, discarded)) {
    sink += std::to_integer<std::uint8_t>(discarded.back());
  }
  return result;
}

Distribution benchmarkRetainedReplacement(
    kinetic::signal::UnixDatagramSignalEndpoint &transport,
    kinetic::signal::SignalTransportPump &pump, Adapter &adapter,
    InputQueue &input, int &source, int &receiver,
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  Distribution result{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    valid = valid && input.tryEnqueue(records[sample]).enqueued();
    valid = valid && adapter.poll(input).forwarded();
    valid = valid && ::close(receiver) == 0;
    receiver = -1;
    valid = valid &&
            pump.pumpOne(adapter).status ==
                kinetic::signal::SignalTransportPumpStatus::TransportClosed;
    std::array<int, 2U> next{-1, -1};
    valid = valid && ::socketpair(AF_UNIX, SOCK_DGRAM, 0, next.data()) == 0;
    const auto started = Clock::now();
    valid = valid && transport.replaceDescriptorQuiescent(next[0]);
    valid = valid && pump.start().status ==
                         kinetic::signal::SignalTransportPumpStatus::Started;
    valid = valid && pump.pumpOne(adapter).sent();
    kinetic::signal::SignalWireFrame received{};
    valid = valid && receiveFrame(next[1], received);
    result.samples[sample] = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                             started)
            .count());
    sink += std::to_integer<std::uint8_t>(received.back());
    valid = valid && ::close(source) == 0;
    source = next[0];
    receiver = next[1];
  }
  result.sort();
  return result;
}

} // namespace

int main() {
  bool records_valid = true;
  std::uint64_t sink = 0U;
  const auto records = makeRecords(records_valid);
  const auto frame = makeFrame(records.front(), records_valid);

  SocketPair direct_pair{};
  kinetic::signal::UnixDatagramSignalEndpoint direct_transport{};
  bool direct_valid =
      direct_pair.valid() &&
      direct_transport.replaceDescriptorQuiescent(direct_pair.descriptors[0]);
  const auto direct_endpoint = direct_transport.endpoint();
  direct_valid = direct_endpoint.start(direct_endpoint.context) && direct_valid;
  const Distribution direct = benchmarkEndpointSend(
      direct_endpoint, direct_pair.descriptors[1], frame, direct_valid, sink);

  SocketPair pump_pair{};
  kinetic::signal::UnixDatagramSignalEndpoint pump_transport{};
  kinetic::signal::SignalTransportPump pump{};
  InputQueue input{};
  Adapter adapter{};
  bool pump_valid =
      pump_pair.valid() &&
      pump_transport.replaceDescriptorQuiescent(pump_pair.descriptors[0]);
  pump_valid = pump.configureQuiescent(pump_transport.endpoint()).status ==
                   kinetic::signal::SignalTransportPumpStatus::Configured &&
               pump_valid;
  pump_valid = pump.start().status ==
                   kinetic::signal::SignalTransportPumpStatus::Started &&
               pump_valid;
  const Distribution pumped =
      benchmarkPumpSend(pump, adapter, input, pump_pair.descriptors[1], records,
                        pump_valid, sink);

  SocketPair receive_pair{};
  bool receive_valid = receive_pair.valid();
  const Distribution receive =
      benchmarkReceive(receive_pair.descriptors[0], receive_pair.descriptors[1],
                       frame, false, receive_valid, sink);
  const Distribution receive_decode =
      benchmarkReceive(receive_pair.descriptors[0], receive_pair.descriptors[1],
                       frame, true, receive_valid, sink);
  bool backpressure_valid = true;
  const Distribution backpressure =
      benchmarkBackpressure(direct_endpoint, direct_pair.descriptors[1], frame,
                            backpressure_valid, sink);

  int recovery_descriptors[2]{-1, -1};
  bool recovery_valid =
      ::socketpair(AF_UNIX, SOCK_DGRAM, 0, recovery_descriptors) == 0;
  kinetic::signal::UnixDatagramSignalEndpoint recovery_transport{};
  kinetic::signal::SignalTransportPump recovery_pump{};
  InputQueue recovery_input{};
  Adapter recovery_adapter{};
  recovery_valid =
      recovery_transport.replaceDescriptorQuiescent(recovery_descriptors[0]) &&
      recovery_valid;
  recovery_valid =
      recovery_pump.configureQuiescent(recovery_transport.endpoint()).status ==
          kinetic::signal::SignalTransportPumpStatus::Configured &&
      recovery_valid;
  recovery_valid = recovery_pump.start().status ==
                       kinetic::signal::SignalTransportPumpStatus::Started &&
                   recovery_valid;
  Distribution recovery = benchmarkRetainedReplacement(
      recovery_transport, recovery_pump, recovery_adapter, recovery_input,
      recovery_descriptors[0], recovery_descriptors[1], records, recovery_valid,
      sink);
  for (const int descriptor : recovery_descriptors) {
    if (descriptor >= 0) {
      recovery_valid = ::close(descriptor) == 0 && recovery_valid;
    }
  }

  const bool valid = records_valid && direct_valid && pump_valid &&
                     receive_valid && backpressure_valid && recovery_valid;

  std::cout << "unix_datagram_transport_gate=" << (valid ? "pass" : "fail")
            << " stages=" << records_valid << direct_valid << pump_valid
            << receive_valid << backpressure_valid << recovery_valid
            << " frame_bytes=" << frame.size() << " batch_size=" << kBatchSize
            << " samples=" << kSamples
            << " endpoint_send_p50_ns=" << direct.quantile(0.50)
            << " endpoint_send_p99_ns=" << direct.quantile(0.99)
            << " pump_send_p50_ns=" << pumped.quantile(0.50)
            << " pump_send_p99_ns=" << pumped.quantile(0.99)
            << " receive_p50_ns=" << receive.quantile(0.50)
            << " receive_p99_ns=" << receive.quantile(0.99)
            << " receive_decode_p50_ns=" << receive_decode.quantile(0.50)
            << " receive_decode_p99_ns=" << receive_decode.quantile(0.99)
            << " saturated_retry_p50_ns=" << backpressure.quantile(0.50)
            << " saturated_retry_p99_ns=" << backpressure.quantile(0.99)
            << " replace_retry_receive_p50_ns=" << recovery.quantile(0.50)
            << " replace_retry_receive_p99_ns=" << recovery.quantile(0.99)
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
