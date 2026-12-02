#include "kinetic/performance/ClockCalibrationWireReplay.h"

#include <cassert>
#include <span>

int main() {
    using namespace kinetic::performance;
    ClockCalibrationContract contract{};
    contract.producer_domain = ClockDomainId::Monotonic;
    contract.consumer_domain = ClockDomainId::Monotonic;
    contract.minimum_samples = 4U;
    contract.max_abs_offset_ns = 100U;
    contract.max_jitter_ns = 0U;

    ClockCalibrationTrace<8U> source;
    for (std::uint64_t sequence = 1U; sequence <= 4U; ++sequence) {
        assert(source.add({sequence, 1'000U + sequence,
                           1'012U + sequence})
                   .accepted());
    }
    ClockTraceWireBuffer<8U> wire;
    const auto encoded = encodeClockCalibrationTrace(source, wire);
    assert(encoded.valid());
    const auto replayed = replayClockCalibrationWire<8U>(
        std::span<const std::byte>(wire.bytes.data(), wire.size), contract,
        5'000U, 10'000U);
    assert(replayed.valid());
    assert(replayed.deployment.profile.offset_ns == 12);

    auto corrupted = wire;
    corrupted.bytes[corrupted.size - 1U] ^= std::byte{1};
    const auto rejected = replayClockCalibrationWire<8U>(
        std::span<const std::byte>(corrupted.bytes.data(), corrupted.size),
        contract, 5'000U, 0U);
    assert(!rejected.valid());
    assert(rejected.status == ClockWireReplayStatus::DecodeRejected);
    return 0;
}
