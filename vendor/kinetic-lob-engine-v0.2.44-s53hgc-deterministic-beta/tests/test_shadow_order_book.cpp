#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/shadow/ShadowOrderBook.h"

#include <cassert>

static kinetic::contract::CanonicalRecord makeRecord(
    kinetic::contract::EventType type, std::uint64_t id, std::uint64_t size) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = id;
    record.feed_sequence = id;
    record.instrument_id = 42U;
    record.event_type = type;
    record.side = kinetic::contract::Side::Ask;
    record.order_id = id;
    record.price_ticks = 100;
    record.size_lots = size;
    return record;
}

int main() {
    kinetic::shadow::ShadowOrderBook<2U> book{};
    auto add = book.apply(makeRecord(kinetic::contract::EventType::Add, 10U, 8U));
    assert(add.status == kinetic::shadow::ApplyStatus::Applied);
    assert(book.active(10U));
    assert(book.quantity(10U) == 8U);

    auto duplicate = book.apply(
        makeRecord(kinetic::contract::EventType::Add, 10U, 4U));
    assert(duplicate.status == kinetic::shadow::ApplyStatus::Ignored);
    assert(book.quantity(10U) == 8U);

    auto execute = book.apply(
        makeRecord(kinetic::contract::EventType::Execute, 10U, 3U));
    assert(execute.status == kinetic::shadow::ApplyStatus::Applied);
    assert(execute.quantity_before == 8U);
    assert(execute.quantity_after == 5U);

    auto cancel = book.apply(
        makeRecord(kinetic::contract::EventType::Cancel, 10U, 5U));
    assert(cancel.status == kinetic::shadow::ApplyStatus::Applied);
    assert(!book.active(10U));
    assert(book.activeCount() == 0U);

    auto unknown = book.apply(
        makeRecord(kinetic::contract::EventType::Delete, 99U, 0U));
    assert(unknown.status == kinetic::shadow::ApplyStatus::UnknownOrder);
    auto invalid = book.apply(
        makeRecord(kinetic::contract::EventType::Add, 11U, 0U));
    assert(invalid.status == kinetic::shadow::ApplyStatus::Invalid);
    return 0;
}
