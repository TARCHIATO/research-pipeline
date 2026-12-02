#include "kinetic/signal/SignalTransportPump.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using InputQueue = kinetic::signal::BoundedSignalPublicationQueue<64U>;
using Adapter = kinetic::signal::SignalWireAdapter<64U>;
constexpr std::size_t kWarmup = 30U;
constexpr std::size_t kSamples = 500U;
constexpr std::size_t kBatchSize = 32U;
constexpr std::size_t kTotalOperations = (kWarmup + kSamples) * kBatchSize;

struct Distribution final {
  std::array<std::uint64_t, kSamples> samples{};

  void sort() noexcept { std::sort(samples.begin(), samples.end()); }

  [[nodiscard]] std::uint64_t quantile(const double fraction) const noexcept {
    return samples[static_cast<std::size_t>(
        fraction * static_cast<double>(kSamples - 1U))];
  }
};

template <typename Function>
std::uint64_t measurePerOperation(Function &&function) noexcept {
  const auto started = Clock::now();
  function();
  const auto elapsed = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                           started)
          .count());
  return elapsed / kBatchSize;
}

struct BenchmarkTransport final {
  kinetic::signal::SignalWireFrame last{};
  kinetic::signal::SignalTransportSendStatus send_status{
      kinetic::signal::SignalTransportSendStatus::Sent};
  std::uint64_t sent{};
  bool running{};
};

bool start(void *context) noexcept {
  static_cast<BenchmarkTransport *>(context)->running = true;
  return true;
}

kinetic::signal::SignalTransportSendStatus
send(void *context, const kinetic::signal::SignalWireFrame &frame) noexcept {
  auto &transport = *static_cast<BenchmarkTransport *>(context);
  if (!transport.running) {
    return kinetic::signal::SignalTransportSendStatus::Closed;
  }
  if (transport.send_status !=
      kinetic::signal::SignalTransportSendStatus::Sent) {
    return transport.send_status;
  }
  transport.last = frame;
  ++transport.sent;
  return kinetic::signal::SignalTransportSendStatus::Sent;
}

bool stop(void *context) noexcept {
  static_cast<BenchmarkTransport *>(context)->running = false;
  return true;
}

bool recover(void *context) noexcept {
  auto &transport = *static_cast<BenchmarkTransport *>(context);
  transport.running = false;
  transport.send_status = kinetic::signal::SignalTransportSendStatus::Sent;
  return true;
}

kinetic::signal::SignalTransportEndpoint
endpoint(BenchmarkTransport &transport) noexcept {
  return {&transport, start, send, stop, recover};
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
  records.reserve(kTotalOperations);
  kinetic::signal::SignalPublisher publisher{};
  for (std::uint64_t sequence = 1U; sequence <= kTotalOperations; ++sequence) {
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

bool configure(kinetic::signal::SignalTransportPump &pump,
               BenchmarkTransport &transport) noexcept {
  return pump.configureQuiescent(endpoint(transport)).status ==
             kinetic::signal::SignalTransportPumpStatus::Configured &&
         pump.start().status ==
             kinetic::signal::SignalTransportPumpStatus::Started;
}

Distribution benchmarkDirectSend(const kinetic::signal::SignalWireFrame &frame,
                                 bool &valid, std::uint64_t &sink) noexcept {
  BenchmarkTransport transport{};
  const auto transport_endpoint = endpoint(transport);
  valid = valid && transport_endpoint.start(transport_endpoint.context);
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto status =
          transport_endpoint.try_send(transport_endpoint.context, frame);
      valid =
          valid && status == kinetic::signal::SignalTransportSendStatus::Sent;
      sink += std::to_integer<std::uint8_t>(transport.last.back());
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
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
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  InputQueue input{};
  Adapter adapter{};
  BenchmarkTransport transport{};
  kinetic::signal::SignalTransportPump pump{};
  valid = valid && configure(pump, transport);
  std::size_t offset = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = pump.pumpOne(adapter);
      valid = valid && result.sent();
      sink += std::to_integer<std::uint8_t>(transport.last.back());
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    prepareWireBatch(input, adapter, records, offset, valid);
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    prepareWireBatch(input, adapter, records, offset, valid);
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkEmptyPump(bool &valid, std::uint64_t &sink) noexcept {
  Adapter adapter{};
  BenchmarkTransport transport{};
  kinetic::signal::SignalTransportPump pump{};
  valid = valid && configure(pump, transport);
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = pump.pumpOne(adapter);
      valid =
          valid && result.status ==
                       kinetic::signal::SignalTransportPumpStatus::InputEmpty;
      sink += static_cast<std::uint8_t>(result.status);
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution
benchmarkBackpressure(const kinetic::signal::PublishedSignalRecord &record,
                      bool &valid, std::uint64_t &sink) noexcept {
  InputQueue input{};
  Adapter adapter{};
  BenchmarkTransport transport{};
  kinetic::signal::SignalTransportPump pump{};
  valid = valid && configure(pump, transport);
  valid = valid && input.tryEnqueue(record).enqueued();
  valid = valid && adapter.poll(input).forwarded();
  transport.send_status =
      kinetic::signal::SignalTransportSendStatus::Backpressure;
  valid = valid && pump.pumpOne(adapter).status ==
                       kinetic::signal::SignalTransportPumpStatus::Backpressure;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = pump.pumpOne(adapter);
      valid =
          valid && result.status ==
                       kinetic::signal::SignalTransportPumpStatus::Backpressure;
      sink += static_cast<std::uint8_t>(result.status);
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkDrain(bool &valid, std::uint64_t &sink) noexcept {
  std::array<Adapter, kBatchSize> adapters{};
  std::array<BenchmarkTransport, kBatchSize> transports{};
  std::array<kinetic::signal::SignalTransportPump, kBatchSize> pumps{};
  for (std::size_t index = 0U; index < kBatchSize; ++index) {
    valid = valid && configure(pumps[index], transports[index]);
  }
  const auto prepare = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      if (pumps[index].lifecycle() ==
          kinetic::signal::SignalTransportLifecycle::Stopped) {
        valid =
            valid && pumps[index].start().status ==
                         kinetic::signal::SignalTransportPumpStatus::Started;
      }
      valid = valid &&
              pumps[index].requestDrain().status ==
                  kinetic::signal::SignalTransportPumpStatus::DrainRequested;
    }
  };
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = pumps[index].pumpOne(adapters[index]);
      valid = valid &&
              result.status ==
                  kinetic::signal::SignalTransportPumpStatus::DrainComplete;
      sink += static_cast<std::uint8_t>(result.status);
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    prepare();
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    prepare();
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkRestartRetry(bool &valid, std::uint64_t &sink) noexcept {
  std::array<InputQueue, kBatchSize> inputs{};
  std::array<Adapter, kBatchSize> adapters{};
  std::array<BenchmarkTransport, kBatchSize> transports{};
  std::array<kinetic::signal::SignalTransportPump, kBatchSize> pumps{};
  std::array<kinetic::signal::SignalPublisher, kBatchSize> publishers{};
  std::array<std::uint64_t, kBatchSize> sequences{};
  for (std::size_t index = 0U; index < kBatchSize; ++index) {
    valid = valid && configure(pumps[index], transports[index]);
  }
  const auto prepare = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      ++sequences[index];
      const auto published =
          publishers[index].publish(publicationInput(sequences[index]));
      valid = valid && published.published();
      valid = valid && inputs[index].tryEnqueue(published.record).enqueued();
      valid = valid && adapters[index].poll(inputs[index]).forwarded();
      transports[index].send_status =
          kinetic::signal::SignalTransportSendStatus::Closed;
      valid = valid &&
              pumps[index].pumpOne(adapters[index]).status ==
                  kinetic::signal::SignalTransportPumpStatus::TransportClosed;
      transports[index].send_status =
          kinetic::signal::SignalTransportSendStatus::Sent;
    }
  };
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      valid = valid && pumps[index].start().status ==
                           kinetic::signal::SignalTransportPumpStatus::Started;
      const auto result = pumps[index].pumpOne(adapters[index]);
      valid = valid && result.sent();
      sink += std::to_integer<std::uint8_t>(transports[index].last.back());
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    prepare();
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    prepare();
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

} // namespace

int main() {
  bool valid = true;
  std::uint64_t sink = 0U;
  const auto records = makeRecords(valid);
  const auto frame = makeFrame(records.front(), valid);
  const Distribution direct = benchmarkDirectSend(frame, valid, sink);
  const Distribution pump = benchmarkPumpSend(records, valid, sink);
  const Distribution empty = benchmarkEmptyPump(valid, sink);
  const Distribution backpressure =
      benchmarkBackpressure(records.front(), valid, sink);
  const Distribution restart = benchmarkRestartRetry(valid, sink);
  const Distribution drain = benchmarkDrain(valid, sink);
  std::cout << "signal_transport_gate=" << (valid ? "pass" : "fail")
            << " batch_size=" << kBatchSize << " samples=" << kSamples
            << " direct_send_p50_ns=" << direct.quantile(0.50)
            << " direct_send_p99_ns=" << direct.quantile(0.99)
            << " pump_send_p50_ns=" << pump.quantile(0.50)
            << " pump_send_p99_ns=" << pump.quantile(0.99)
            << " pump_increment_p50_ns="
            << static_cast<std::int64_t>(pump.quantile(0.50)) -
                   static_cast<std::int64_t>(direct.quantile(0.50))
            << " empty_p50_ns=" << empty.quantile(0.50)
            << " empty_p99_ns=" << empty.quantile(0.99)
            << " backpressure_p50_ns=" << backpressure.quantile(0.50)
            << " backpressure_p99_ns=" << backpressure.quantile(0.99)
            << " restart_retry_p50_ns=" << restart.quantile(0.50)
            << " restart_retry_p99_ns=" << restart.quantile(0.99)
            << " drain_p50_ns=" << drain.quantile(0.50)
            << " drain_p99_ns=" << drain.quantile(0.99) << " sink=" << sink
            << '\n';
  return valid ? 0 : 1;
}
