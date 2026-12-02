#include "kinetic/performance/ClockCalibrationSession.h"
#include "kinetic/performance/HostClock.h"

#include <cstdint>
#include <iostream>

int main() {
    using namespace kinetic::performance;
    constexpr std::size_t kSamples = 64U;
    const HostClockCapabilities capabilities = queryHostClockCapabilities();
    if (!capabilities.supports(ClockDomainId::Monotonic)) {
        std::cerr << "clock_probe=unsupported domain=monotonic\n";
        return 1;
    }

    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = kSamples;
    contract.max_abs_offset_ns = 1'000'000U;
    contract.max_jitter_ns = 100'000U;
    ClockCalibrationSession<kSamples> session(contract);

    for (std::uint64_t sequence = 1U; sequence <= kSamples; ++sequence) {
        const HostClockRead producer = readHostClock(contract.producer_domain);
        if (!producer.valid() ||
            !session.capture(sequence, producer.timestamp_ns).accepted()) {
            std::cerr << "clock_probe=capture_rejected sequence=" << sequence
                      << '\n';
            return 1;
        }
    }
    const HostClockRead finalized_at =
        readHostClock(contract.consumer_domain);
    if (!finalized_at.valid()) {
        std::cerr << "clock_probe=finalization_clock_rejected\n";
        return 1;
    }
    constexpr std::uint64_t kProfileLifetimeNs = 60'000'000'000U;
    ClockTraceWireBuffer<kSamples> wire{};
    ClockCalibrationProfile profile{};
    const auto result = session.finalize(
        finalized_at.timestamp_ns,
        finalized_at.timestamp_ns + kProfileLifetimeNs, wire, profile);
    std::cout << "clock_probe=" << (result.valid() ? "pass" : "fail")
              << " samples=" << result.deployment.report.samples
              << " offset_ns=" << result.deployment.report.calibration.offset_ns
              << " jitter_ns=" << result.deployment.report.calibration.jitter_ns
              << " trace_checksum="
              << result.deployment.report.trace_checksum
              << " profile_checksum=" << profile.checksum
              << " wire_bytes=" << wire.size << '\n';
    return result.valid() ? 0 : 1;
}
