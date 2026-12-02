#include "kinetic/performance/ClockCalibrationTraceCodec.h"

#include <cassert>
#include <span>

int main() {
    using namespace kinetic::performance;
    ClockCalibrationTrace<4U> source;
    assert(source.add({1U, 1'000U, 1'012U}).accepted());
    assert(source.add({2U, 1'001U, 1'013U}).accepted());
    assert(source.add({3U, 1'002U, 1'014U}).accepted());

    ClockTraceWireBuffer<4U> wire;
    const auto encoded = encodeClockCalibrationTrace(source, wire);
    assert(encoded.valid());
    assert(encoded.bytes == wire.size);

    ClockCalibrationTrace<4U> decoded;
    const auto roundtrip = decodeClockCalibrationTrace(
        std::span<const std::byte>(wire.bytes.data(), wire.size), decoded);
    assert(roundtrip.valid());
    assert(decoded.size() == source.size());
    assert(decoded.samples()[1].consumer_ts_ns == 1'013U);
    assert(decoded.checksum() == source.checksum());

    auto corrupted = wire;
    corrupted.bytes[corrupted.size - 1U] ^= std::byte{1};
    assert(decodeClockCalibrationTrace(
               std::span<const std::byte>(corrupted.bytes.data(),
                                          corrupted.size),
               decoded)
               .status == ClockTraceCodecStatus::ChecksumMismatch);
    assert(decodeClockCalibrationTrace(
               std::span<const std::byte>(wire.bytes.data(), 8U), decoded)
               .status == ClockTraceCodecStatus::BufferTooSmall);
    return 0;
}
