#include "kinetic/signal/SignalWireAdapter.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using InputQueue = kinetic::signal::BoundedSignalPublicationQueue<64U>;
using Adapter = kinetic::signal::SignalWireAdapter<64U>;
constexpr std::size_t kWarmup = 30U;
constexpr std::size_t kSamples = 500U;
constexpr std::size_t kBatchSize = 32U;
constexpr std::size_t kTotalOperations = (kWarmup + kSamples) * kBatchSize;
constexpr std::size_t kConcurrentRecords = 100'000U;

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

std::vector<kinetic::signal::PublishedSignalRecord>
makeRecords(const std::size_t count, bool &valid) {
  std::vector<kinetic::signal::PublishedSignalRecord> records{};
  records.reserve(count);
  kinetic::signal::SignalPublisher publisher{};
  for (std::uint64_t sequence = 1U; sequence <= count; ++sequence) {
    const auto published = publisher.publish(publicationInput(sequence));
    valid = valid && published.published();
    records.push_back(published.record);
  }
  return records;
}

std::vector<kinetic::signal::SignalWireFrame>
makeFrames(const std::vector<kinetic::signal::PublishedSignalRecord> &records,
           bool &valid) {
  std::vector<kinetic::signal::SignalWireFrame> frames(records.size());
  for (std::size_t index = 0U; index < records.size(); ++index) {
    valid = valid && kinetic::signal::encodeSignalWireFrame(records[index],
                                                            frames[index])
                         .valid();
  }
  return frames;
}

Distribution benchmarkEncode(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  std::size_t offset = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      kinetic::signal::SignalWireFrame frame{};
      const auto result =
          kinetic::signal::encodeSignalWireFrame(records[offset++], frame);
      valid = valid && result.valid();
      sink += std::to_integer<std::uint8_t>(frame.back());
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
benchmarkDecode(const std::vector<kinetic::signal::SignalWireFrame> &frames,
                bool &valid, std::uint64_t &sink) noexcept {
  std::size_t offset = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      kinetic::signal::PublishedSignalRecord record{};
      const auto result =
          kinetic::signal::decodeSignalWireFrame(frames[offset++], record);
      valid = valid && result.valid();
      sink += record.payload_checksum;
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

void enqueueBatch(
    InputQueue &input,
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    std::size_t &offset, bool &valid) noexcept {
  for (std::size_t index = 0U; index < kBatchSize; ++index) {
    valid = valid && input.tryEnqueue(records[offset++]).enqueued();
  }
}

Distribution benchmarkIntegratedForward(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  InputQueue input{};
  Adapter adapter{};
  std::size_t offset = 0U;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = adapter.poll(input);
      valid = valid && result.forwarded();
      sink += std::to_integer<std::uint8_t>(result.frame.back());
    }
  };
  const auto drain = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto popped = adapter.tryPopWire();
      valid = valid && popped.popped();
      sink += std::to_integer<std::uint8_t>(popped.frame.front());
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    enqueueBatch(input, records, offset, valid);
    batch();
    drain();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    enqueueBatch(input, records, offset, valid);
    distribution.samples[sample] = measurePerOperation(batch);
    drain();
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkWirePop(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  InputQueue input{};
  Adapter adapter{};
  std::size_t offset = 0U;
  const auto fill = [&] {
    enqueueBatch(input, records, offset, valid);
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      valid = valid && adapter.poll(input).forwarded();
    }
  };
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto popped = adapter.tryPopWire();
      valid = valid && popped.popped();
      sink += std::to_integer<std::uint8_t>(popped.frame.back());
    }
  };
  for (std::size_t warmup = 0U; warmup < kWarmup; ++warmup) {
    fill();
    batch();
  }
  Distribution distribution{};
  for (std::size_t sample = 0U; sample < kSamples; ++sample) {
    fill();
    distribution.samples[sample] = measurePerOperation(batch);
  }
  distribution.sort();
  return distribution;
}

Distribution benchmarkBackpressureRetry(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) noexcept {
  kinetic::signal::BoundedSignalPublicationQueue<4U> input{};
  kinetic::signal::SignalWireAdapter<2U> adapter{};
  for (std::size_t index = 0U; index < 2U; ++index) {
    valid = valid && input.tryEnqueue(records[index]).enqueued();
    valid = valid && adapter.poll(input).forwarded();
  }
  valid = valid && input.tryEnqueue(records[2]).enqueued();
  valid =
      valid && adapter.poll(input).status ==
                   kinetic::signal::SignalWireAdapterStatus::SinkBackpressure;
  const auto batch = [&] {
    for (std::size_t index = 0U; index < kBatchSize; ++index) {
      const auto result = adapter.poll(input);
      valid = valid &&
              result.status ==
                  kinetic::signal::SignalWireAdapterStatus::SinkBackpressure;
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

std::uint64_t benchmarkConcurrentTransfer(
    const std::vector<kinetic::signal::PublishedSignalRecord> &records,
    bool &valid, std::uint64_t &sink) {
  kinetic::signal::BoundedSignalPublicationQueue<64U> input{};
  kinetic::signal::SignalWireAdapter<1024U> adapter{};
  std::atomic<bool> start{false};
  std::uint64_t consumer_sink = 0U;
  bool consumer_valid = true;
  std::thread consumer([&] {
    while (!start.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    for (std::size_t expected = 0U; expected < records.size();) {
      const auto popped = adapter.tryPopWire();
      if (!popped.popped()) {
        std::this_thread::yield();
        continue;
      }
      kinetic::signal::PublishedSignalRecord decoded{};
      consumer_valid =
          consumer_valid &&
          kinetic::signal::decodeSignalWireFrame(popped.frame, decoded).valid();
      consumer_valid =
          consumer_valid && decoded.kinetic_sequence == expected + 1U;
      consumer_sink += decoded.payload_checksum;
      ++expected;
    }
  });
  const auto started = Clock::now();
  start.store(true, std::memory_order_release);
  for (const auto &record : records) {
    valid = valid && input.tryEnqueue(record).enqueued();
    for (;;) {
      const auto forwarded = adapter.poll(input);
      if (forwarded.forwarded()) {
        break;
      }
      valid = valid &&
              forwarded.status ==
                  kinetic::signal::SignalWireAdapterStatus::SinkBackpressure;
      std::this_thread::yield();
    }
  }
  consumer.join();
  const auto elapsed = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                           started)
          .count());
  valid = valid && consumer_valid && !adapter.hasPendingFrame() &&
          adapter.wireSize() == 0U;
  sink += consumer_sink;
  return elapsed / records.size();
}

} // namespace

int main() {
  bool valid = true;
  std::uint64_t sink = 0U;
  const auto records = makeRecords(kTotalOperations, valid);
  const auto frames = makeFrames(records, valid);
  const Distribution encode = benchmarkEncode(records, valid, sink);
  const Distribution decode = benchmarkDecode(frames, valid, sink);
  const Distribution integrated =
      benchmarkIntegratedForward(records, valid, sink);
  const Distribution wire_pop = benchmarkWirePop(records, valid, sink);
  const Distribution backpressure =
      benchmarkBackpressureRetry(records, valid, sink);
  const auto concurrent_records = makeRecords(kConcurrentRecords, valid);
  const std::uint64_t concurrent_ns =
      benchmarkConcurrentTransfer(concurrent_records, valid, sink);
  std::cout << "signal_wire_gate=" << (valid ? "pass" : "fail")
            << " frame_bytes=" << kinetic::signal::kSignalWireFrameBytes
            << " batch_size=" << kBatchSize << " samples=" << kSamples
            << " encode_p50_ns=" << encode.quantile(0.50)
            << " encode_p99_ns=" << encode.quantile(0.99)
            << " decode_p50_ns=" << decode.quantile(0.50)
            << " decode_p99_ns=" << decode.quantile(0.99)
            << " integrated_forward_p50_ns=" << integrated.quantile(0.50)
            << " integrated_forward_p99_ns=" << integrated.quantile(0.99)
            << " wire_pop_p50_ns=" << wire_pop.quantile(0.50)
            << " wire_pop_p99_ns=" << wire_pop.quantile(0.99)
            << " backpressure_retry_p50_ns=" << backpressure.quantile(0.50)
            << " backpressure_retry_p99_ns=" << backpressure.quantile(0.99)
            << " concurrent_transfer_ns_per_record=" << concurrent_ns
            << " concurrent_records=" << concurrent_records.size()
            << " sink=" << sink << '\n';
  return valid ? 0 : 1;
}
