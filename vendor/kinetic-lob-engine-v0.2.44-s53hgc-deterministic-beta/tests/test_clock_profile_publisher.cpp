#include "kinetic/performance/ClockProfilePublisher.h"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <thread>

namespace {

kinetic::performance::ClockCalibrationProfile makeProfile(
    const std::int64_t offset_ns, const std::uint64_t calibrated_at_ns) {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 8U;
    contract.max_abs_offset_ns = 1'000'000U;
    contract.max_jitter_ns = 1'000U;
    ClockCalibrationResult calibration{};
    calibration.status = ClockCalibrationStatus::Valid;
    calibration.samples = 16U;
    calibration.offset_ns = offset_ns;
    calibration.jitter_ns = 10U;
    const auto built = makeClockCalibrationProfile(
        contract, calibration, calibrated_at_ns, 0U);
    assert(built.valid());
    return built.profile;
}

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockProfilePublisher publisher;
    ClockCalibrationProfile loaded{};
    assert(publisher.tryRead(1U, loaded).status ==
           ClockProfileReadStatus::Empty);

    auto invalid = makeProfile(1, 1U);
    invalid.checksum ^= 1U;
    assert(publisher.tryPublish(invalid, 1U).status ==
           ClockProfilePublishStatus::InvalidProfile);
    assert(publisher.tryPublish(makeProfile(11, 1U), 1U).valid());
    const auto first = publisher.tryRead(1U, loaded);
    assert(first.valid());
    assert(first.generation == 1U);
    assert(loaded.offset_ns == 11);

    constexpr std::uint64_t kPublications = 20'000U;
    std::atomic<bool> start{false};
    std::atomic<bool> done{false};
    std::atomic<bool> observed_update{false};
    std::atomic<std::uint64_t> valid_reads{0U};
    std::atomic<std::uint64_t> bad_reads{0U};
    std::thread reader([&] {
        while (!start.load(std::memory_order_acquire)) {
        }
        ClockCalibrationProfile profile{};
        while (!done.load(std::memory_order_acquire)) {
            const auto result = publisher.tryRead(1U, profile);
            if (result.valid()) {
                valid_reads.fetch_add(1U, std::memory_order_relaxed);
                if (result.generation > 1U) {
                    observed_update.store(true, std::memory_order_release);
                    observed_update.notify_one();
                }
                if (profile.checksum != checksumClockProfile(profile) ||
                    profile.offset_ns < 0 ||
                    profile.offset_ns >
                        static_cast<std::int64_t>(kPublications)) {
                    bad_reads.fetch_add(1U, std::memory_order_relaxed);
                }
            }
        }
    });
    start.store(true, std::memory_order_release);
    std::uint64_t published = 0U;
    while (published < kPublications) {
        const auto result = publisher.tryPublish(
            makeProfile(static_cast<std::int64_t>(published), published + 2U),
            1U);
        if (result.valid()) {
            ++published;
            if (published == 1U) {
                // The bounded writer cannot finish before the reader sees a new generation.
                observed_update.wait(false, std::memory_order_acquire);
            }
        }
    }
    done.store(true, std::memory_order_release);
    reader.join();
    assert(valid_reads.load(std::memory_order_relaxed) != 0U);
    assert(bad_reads.load(std::memory_order_relaxed) == 0U);
    assert(publisher.generation() == kPublications + 1U);
    const auto final_read = publisher.tryRead(1U, loaded);
    assert(final_read.valid());
    assert(final_read.generation == kPublications + 1U);
    assert(loaded.offset_ns == static_cast<std::int64_t>(kPublications - 1U));
    return 0;
}
