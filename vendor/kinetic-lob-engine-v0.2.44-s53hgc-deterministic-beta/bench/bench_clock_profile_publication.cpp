#include "kinetic/performance/ClockProfilePublisher.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;
constexpr std::uint64_t kRotations = 1'000'000U;
constexpr std::uint64_t kBudgetNsPerRotation = 2'000U;

kinetic::performance::ClockCalibrationProfile makeProfile(
    const std::int64_t offset_ns) {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 16U;
    contract.max_abs_offset_ns = 1'000'000U;
    contract.max_jitter_ns = 10'000U;
    ClockCalibrationResult calibration{};
    calibration.status = ClockCalibrationStatus::Valid;
    calibration.samples = 64U;
    calibration.offset_ns = offset_ns;
    calibration.jitter_ns = 1'000U;
    return makeClockCalibrationProfile(contract, calibration, 1U, 0U).profile;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockProfilePublisher publisher;
    const std::array<ClockCalibrationProfile, 2U> profiles{
        makeProfile(10), makeProfile(11)};
    ClockCalibrationProfile loaded{};
    std::int64_t sink = 0;

    const auto started = Clock::now();
    for (std::uint64_t rotation = 0U; rotation < kRotations; ++rotation) {
        const auto& profile = profiles[static_cast<std::size_t>(rotation & 1U)];
        if (!publisher.tryPublish(profile, 1U).valid()) {
            std::cerr << "profile_publication=publish_rejected\n";
            return 1;
        }
        const auto read = publisher.tryRead(1U, loaded);
        if (!read.valid()) {
            std::cerr << "profile_publication=read_rejected\n";
            return 1;
        }
        sink += loaded.offset_ns;
    }
    const auto elapsed_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() -
                                                             started)
            .count());
    const std::uint64_t ns_per_rotation = elapsed_ns / kRotations;
    const bool accepted = ns_per_rotation <= kBudgetNsPerRotation &&
                          publisher.generation() == kRotations;
    std::cout << "profile_publication=" << (accepted ? "pass" : "fail")
              << " rotations=" << kRotations
              << " ns_per_rotation=" << ns_per_rotation
              << " budget_ns=" << kBudgetNsPerRotation
              << " generation=" << publisher.generation()
              << " sink=" << sink << '\n';
    return accepted ? 0 : 1;
}
