#include "kinetic/ipc/ConsumerPump.h"
#include "kinetic/performance/ConsumerMetrics.h"
#include "kinetic/performance/LatencyGate.h"

#include <chrono>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kSamples = 2000U;

kinetic::contract::CanonicalRecord makeRecord(const std::uint64_t sequence) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = sequence;
    record.price_ticks = 0;
    record.size_lots = 1U;
    return record;
}

}  // namespace

int main() {
    using Pump = kinetic::ipc::ConsumerPump<4096U, 64U, 4096U>;
    Pump::DataQueue data{};
    Pump::ControlQueue controls{};
    kinetic::ipc::ControlBlock block{};
    kinetic::pipeline::KineticPipeline<4096U> pipeline(
        kinetic::pde::PdeParameters{});
    Pump pump(data, controls, block, pipeline, 7U);
    kinetic::performance::ConsumerMetrics<4096U> metrics(50U);
    volatile std::uint64_t sink = 0U;

    for (std::uint64_t sequence = 1U; sequence <= kSamples; ++sequence) {
        while (!data.tryPush(makeRecord(sequence))) {
        }
        const auto begin = Clock::now();
        const auto result = pump.poll(1U);
        const auto end = Clock::now();
        const auto latency = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
                .count());
        metrics.observe(result, latency);
        sink += result.applied_records;
    }

    const auto snapshot = metrics.snapshot();
    const kinetic::performance::LatencyBudget budget{
        kSamples, 100'000U, 500'000U, 1'000'000U};
    const auto gate = metrics.latencyGate(budget);
    std::cout << "consumer_p50_ns=" << snapshot.latency_p50_ns
              << " consumer_p99_ns=" << snapshot.latency_p99_ns
              << " applied=" << snapshot.applied_records
              << " gate=" << (gate.accepted ? "pass" : "not-run") << " sink=" << sink
              << '\n';
    return sink == kSamples ? 0 : 1;
}
