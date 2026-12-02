#include "kinetic/performance/ClockCalibrationSession.h"
#include "kinetic/performance/ClockCalibrationWireReplay.h"

#include <array>
#include <cassert>
#include <span>

namespace {

struct DeterministicClock final {
    std::array<std::uint64_t, 4U> values{1'011U, 1'021U, 1'031U, 1'041U};
    std::size_t position{};

    kinetic::performance::HostClockRead read(
        kinetic::performance::ClockDomainId) noexcept {
        return {kinetic::performance::HostClockStatus::Valid,
                values[position++], 0};
    }
};

}  // namespace

int main() {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 4U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 0U;

    ClockCalibrationSession<4U, DeterministicClock> session(contract);
    ClockTraceWireBuffer<4U> wire{};
    ClockCalibrationProfile profile{};
    assert(session.finalize(0U, 0U, wire, profile).status ==
           ClockSessionFinalizeStatus::InvalidLifetime);
    assert(session.finalize(5'000U, 0U, wire, profile).status ==
           ClockSessionFinalizeStatus::TraceQualityRejected);
    for (std::uint64_t sequence = 1U; sequence <= 4U; ++sequence) {
        assert(session.capture(sequence, 990U + sequence * 10U).accepted());
    }
    const auto finalized = session.finalize(5'000U, 10'000U, wire, profile);
    assert(finalized.valid());
    assert(session.finalized());
    assert(profile.offset_ns == 11);
    assert(wire.size == 48U + 4U * 24U);
    assert(session.capture(5U, 1'040U).status ==
           ClockSessionCaptureStatus::AlreadyFinalized);
    assert(session.finalize(5'001U, 0U, wire, profile).status ==
           ClockSessionFinalizeStatus::AlreadyFinalized);

    const auto replayed = replayClockCalibrationWire<4U>(
        std::span<const std::byte>(wire.bytes.data(), wire.size), contract,
        5'000U, 10'000U);
    assert(replayed.valid());
    assert(replayed.deployment.profile.checksum == profile.checksum);
    return 0;
}
