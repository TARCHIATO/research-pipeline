#include "kinetic/replay/ReplayTrace.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

static kinetic::contract::CanonicalRecord makeRecord() {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = 17U;
    record.feed_sequence = 101U;
    record.receive_ts_ns = 1000U;
    record.engine_pub_ts_ns = 1010U;
    record.instrument_id = 42U;
    record.price_ticks = -12;
    record.order_id = 9001U;
    record.size_lots = 7U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = kinetic::contract::Side::Ask;
    record.flags = kinetic::contract::FlagAttributed;
    record.signal_payload[0] = std::byte{0xA5};
    record.signal_payload[67] = std::byte{0x5A};
    return record;
}

int main() {
    using namespace kinetic::replay;
    const auto source = makeRecord();
    std::array<std::byte, kTraceFrameBytes> frame{};
    assert(encodeTraceFrame(55U, source, frame));

    DecodedTraceFrame decoded{};
    assert(decodeTraceFrame(frame, decoded) == TraceDecodeStatus::Applied);
    assert(decoded.session_id == 55U);
    assert(decoded.record.kinetic_sequence == source.kinetic_sequence);
    assert(decoded.record.price_ticks == source.price_ticks);
    assert(decoded.record.event_type == source.event_type);
    assert(decoded.record.side == source.side);
    assert(decoded.record.signal_payload == source.signal_payload);

    std::array<std::byte, kTraceFrameBytes> second{};
    assert(encodeTraceFrame(55U, source, second));
    assert(frame == second);

    auto corrupted = frame;
    corrupted[40U] ^= std::byte{1};
    assert(decodeTraceFrame(corrupted, decoded) == TraceDecodeStatus::BadChecksum);
    assert(decodeTraceFrame(
               std::span<const std::byte>(frame.data(), frame.size() - 1U),
               decoded) == TraceDecodeStatus::BadLength);

    auto bad_magic = frame;
    bad_magic[0U] ^= std::byte{1};
    assert(decodeTraceFrame(bad_magic, decoded) == TraceDecodeStatus::BadMagic);

    auto bad_record = frame;
    bad_record[kTraceHeaderBytes + 56U] = std::byte{0};
    detail::putU32(std::span<std::byte>(bad_record), 28U,
                   traceChecksum(std::span<const std::byte>(
                       bad_record).subspan(kTraceHeaderBytes,
                                           kTracePayloadBytes)));
    assert(decodeTraceFrame(bad_record, decoded) ==
           TraceDecodeStatus::InvalidRecord);
    return 0;
}
