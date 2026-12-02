#include "kinetic/replay/ReplayHarness.h"

#include <array>
#include <cassert>
#include <cstdint>

static kinetic::contract::CanonicalRecord makeRecord(
    const std::uint64_t sequence, const kinetic::contract::EventType type,
    const std::uint64_t order_id, const std::uint64_t size) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.event_type = type;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = order_id;
    record.price_ticks = 10;
    record.size_lots = size;
    return record;
}

static kinetic::pde::PdeParameters parameters() {
    kinetic::pde::PdeParameters value{};
    value.dx = 1.0F;
    value.viscosity = 0.0F;
    return value;
}

int main() {
    using kinetic::contract::EventType;
    std::array records{
        makeRecord(1U, EventType::Add, 100U, 8U),
        makeRecord(2U, EventType::Add, 101U, 5U),
        makeRecord(3U, EventType::Execute, 100U, 3U),
        makeRecord(3U, EventType::Execute, 100U, 3U),
        makeRecord(4U, EventType::Delete, 101U, 5U),
        makeRecord(5U, EventType::Cancel, 999U, 1U),
    };

    kinetic::replay::ReplayHarness<16U> first(parameters());
    const auto first_summary = first.replay(7U, records);
    assert(first_summary.ok());
    assert(first_summary.records == records.size());
    assert(first_summary.applied == 4U);
    assert(first_summary.duplicate == 1U);
    assert(first_summary.rejected == 1U);
    assert(first_summary.first_sequence == 1U);
    assert(first_summary.last_sequence == 5U);
    assert(first.pipeline().shadow().quantity(100U) == 5U);
    assert(first.pipeline().shadow().quantity(101U) == 0U);

    kinetic::replay::ReplayHarness<16U> second(parameters());
    const auto second_summary = second.replay(7U, records);
    assert(second_summary.ok());
    assert(second_summary.digest == first_summary.digest);

    auto gap_record = makeRecord(7U, EventType::Add, 200U, 1U);
    const auto gap = first.process(7U, gap_record);
    assert(gap.status == kinetic::pipeline::ProcessStatus::Gap);
    assert(first.summary().oracle_mismatches == 0U);

    auto invalid = makeRecord(8U, EventType::Add, 201U, 1U);
    invalid.event_type = EventType::Invalid;
    const auto invalid_result = first.process(7U, invalid);
    assert(invalid_result.status == kinetic::pipeline::ProcessStatus::InvalidRecord);
    assert(first.pipeline().shadow().quantity(201U) == 0U);
    return 0;
}
