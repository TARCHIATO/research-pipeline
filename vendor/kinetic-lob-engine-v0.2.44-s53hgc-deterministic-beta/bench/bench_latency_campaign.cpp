#include "kinetic/ipc/ConsumerPump.h"
#include "kinetic/performance/LatencyCampaignRunner.h"

#include <chrono>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::size_t kRuns = 5U;
constexpr std::uint64_t kWarmup = 500U;
constexpr std::uint64_t kSamples = 2000U;

kinetic::contract::CanonicalRecord makeRecord(const std::uint64_t sequence) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.event_type = (sequence % 2U) == 1U
                            ? kinetic::contract::EventType::Add
                            : kinetic::contract::EventType::Cancel;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = (sequence + 1U) / 2U;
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
    std::uint64_t sequence = 0U;
    volatile std::uint64_t sink = 0U;

    kinetic::performance::LatencyCampaignConfig config{};
    config.warmup_samples = kWarmup;
    config.sample_capacity = kSamples;
    config.budget = kinetic::performance::LatencyBudget{
        kSamples, 100'000U, 500'000U, 1'000'000U};
    kinetic::performance::LatencyCampaignRunner<kRuns, 4096U> runner(50U,
                                                                        config);
    const auto result = runner.run(kRuns, [&](const std::size_t run,
                                              const std::uint64_t sample) {
        (void)run;
        (void)sample;
        const std::uint64_t next = ++sequence;
        while (!data.tryPush(makeRecord(next))) {
        }
        const auto begin = Clock::now();
        const auto poll = pump.poll(1U);
        const auto end = Clock::now();
        sink += poll.applied_records;
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
                .count());
    });

    std::cout << "runs=" << result.executed_runs
              << " accepted_runs=" << result.accepted_runs
              << " worst_p50_ns=" << result.worst_p50_ns
              << " worst_p99_ns=" << result.worst_p99_ns
              << " worst_p999_ns=" << result.worst_p999_ns
              << " dropped=" << result.dropped_samples
              << " gate=" << (result.accepted ? "pass" : "fail")
              << " sink=" << sink << '\n';
    return result.accepted && sink == kRuns * (kWarmup + kSamples) ? 0 : 1;
}
