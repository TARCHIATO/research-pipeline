#include "kinetic/contract/CanonicalRecord.h"

#include <cassert>
#include <cstring>

using kinetic::contract::CanonicalRecord;
using kinetic::contract::EventType;
using kinetic::contract::FlagHasSignalPayload;
using kinetic::contract::Side;

int main() {
    CanonicalRecord record{};
    record.kinetic_sequence = 1U;
    record.feed_sequence = 7U;
    record.receive_ts_ns = 100U;
    record.engine_pub_ts_ns = 120U;
    record.instrument_id = 42U;
    record.event_type = EventType::Add;
    record.side = Side::Bid;
    record.order_id = 99U;
    record.size_lots = 3U;
    assert(kinetic::contract::validate(record));

    record.event_type = EventType::Invalid;
    assert(!kinetic::contract::validate(record));
    record.event_type = EventType::Add;
    record.order_id = 0U;
    assert(!kinetic::contract::validate(record));

    return 0;
}
