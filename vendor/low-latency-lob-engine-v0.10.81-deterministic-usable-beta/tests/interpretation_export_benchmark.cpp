#include "core/InterpretationExport.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>

namespace {

using namespace lob::domain;

void do_not_optimize(std::uint64_t value) noexcept {
#if defined(__clang__) || defined(__GNUC__)
    asm volatile("" : : "r,m"(value) : "memory");
#else
    static volatile std::uint64_t sink = 0;
    sink = value;
#endif
}

}  // namespace

int main(int argc, char** argv) {
    const std::uint64_t iterations = argc > 1
        ? std::stoull(argv[1])
        : 5'000'000;
    const auto session = SessionId::from_text("BENCHSESS1");
    const auto symbol = Symbol::from("BENCH");
    if (!session || !symbol || iterations == 0) return 2;

    core::InterpretationExportGate gate({true, 1u << 16, 2, true, false,
                                         true, false, false});
    const NormalizedEvent event{
        {{FeedId{7}, ChannelId{3}, *session, TradingDay{20260831}},
         FeedSequence{1}, ExchangeTimestamp{1}, std::nullopt, std::nullopt},
        InstrumentDirectoryEvent{
            InstrumentId{0}, VenueInstrumentId{7}, *symbol, 4, Quantity{100}}};
    const auto transition = TransitionResult::applied(StateValidity::Valid);
    core::InterpretationEvent output{};
    std::uint64_t checksum = 0;

    const auto start = std::chrono::steady_clock::now();
    for (std::uint64_t index = 0; index < iterations; ++index) {
        if (!gate.publish_transition(event, transition, false)) return 3;
        if (!gate.try_consume(output)) return 4;
        checksum += output.kinetic_sequence + output.feed_sequence;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
    do_not_optimize(checksum);
    std::cout << "iterations=" << iterations
              << " event_bytes=" << sizeof(core::InterpretationEvent)
              << " total_ns=" << elapsed_ns
              << " ns_per_round_trip="
              << static_cast<double>(elapsed_ns) /
                     static_cast<double>(iterations)
              << " checksum=" << checksum << '\n';
    return 0;
}
