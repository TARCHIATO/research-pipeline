#include <cassert>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "core/BoundedInterpretationDeliveryQueue.h"

namespace {

using namespace core;
using namespace core::interpretation;

InterpretationEvent event(std::uint64_t sequence) {
    InterpretationEvent value{};
    value.kinetic_sequence = sequence;
    return value;
}

void test_snapshot_is_not_visible_before_commit() {
    BoundedInterpretationDeliveryQueue queue({8, 8});
    InterpretationSnapshotHeader header{};
    header.instrument_count = 1;
    header.active_order_count = 1;
    assert(queue.begin_snapshot(header));
    assert(queue.snapshot_instrument(InterpretationInstrument{}));
    assert(queue.snapshot_order(InterpretationOrder{}));

    InterpretationDeliveryRecord record{};
    assert(!queue.try_pop(record));
    assert(queue.queued_records() == 0);
    assert(queue.commit_snapshot());
    assert(queue.queued_records() == 4);

    std::vector<DeliveryRecordType> types;
    std::uint64_t transaction_id = 0;
    while (queue.try_pop(record)) {
        types.push_back(record.type);
        if (transaction_id == 0) transaction_id = record.transaction_id;
        assert(record.transaction_id == transaction_id);
    }
    assert(transaction_id != 0);
    assert((types == std::vector<DeliveryRecordType>{
        DeliveryRecordType::SnapshotBegin,
        DeliveryRecordType::SnapshotInstrument,
        DeliveryRecordType::SnapshotOrder,
        DeliveryRecordType::SnapshotCommit}));
    assert(queue.status().transactions_committed == 1);
}

void test_replay_abort_discards_every_record() {
    BoundedInterpretationDeliveryQueue queue({8, 8});
    InterpretationControlResponse response{};
    response.status = ControlResponseStatus::ReplayAvailable;
    response.replay_frame_count = 2;
    assert(queue.begin_replay(response));
    assert(queue.replay_event(event(1)));
    assert(queue.replay_event(event(2)));
    queue.abort_replay();
    InterpretationDeliveryRecord record{};
    assert(!queue.try_pop(record));
    assert(queue.status().transactions_aborted == 1);
}

void test_bounded_backpressure_and_recovery() {
    BoundedInterpretationDeliveryQueue queue({4, 4});
    for (std::uint64_t sequence = 1; sequence <= 4; ++sequence)
        assert(queue.live_event(event(sequence)));
    assert(!queue.ready());
    assert(!queue.live_event(event(5)));
    assert(queue.rejection_count() == 1);

    InterpretationDeliveryRecord record{};
    assert(queue.try_pop(record));
    assert(record.event.kinetic_sequence == 1);
    assert(queue.ready());
    assert(queue.live_event(event(5)));
    const auto status = queue.status();
    assert(status.capacity == 4 && status.queued_records == 4);
    assert(status.high_watermark == 4);
    assert(status.records_enqueued == 5 && status.records_dequeued == 1);
}

void test_transaction_commit_is_all_or_nothing_under_pressure() {
    BoundedInterpretationDeliveryQueue queue({4, 4});
    assert(queue.live_event(event(1)));
    assert(queue.live_event(event(2)));
    assert(queue.live_event(event(3)));
    InterpretationSnapshotHeader header{};
    assert(queue.begin_snapshot(header));
    assert(!queue.commit_snapshot());
    queue.abort_snapshot();
    assert(queue.queued_records() == 3);

    InterpretationDeliveryRecord record{};
    for (std::uint64_t sequence = 1; sequence <= 3; ++sequence) {
        assert(queue.try_pop(record));
        assert(record.type == DeliveryRecordType::LiveEvent);
        assert(record.event.kinetic_sequence == sequence);
    }
    assert(!queue.try_pop(record));
    assert(queue.status().transactions_aborted == 1);
}

void test_advertised_transaction_and_configuration_limits() {
    bool threw = false;
    try {
        BoundedInterpretationDeliveryQueue invalid({1, 2});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);

    BoundedInterpretationDeliveryQueue queue({4, 4});
    InterpretationSnapshotHeader oversized{};
    oversized.instrument_count = 3;
    assert(!queue.begin_snapshot(oversized));
    assert(queue.rejection_count() == 1);

    InterpretationSnapshotHeader incomplete{};
    incomplete.instrument_count = 1;
    assert(queue.begin_snapshot(incomplete));
    assert(!queue.commit_snapshot());
    queue.abort_snapshot();
    assert(queue.queued_records() == 0);
    queue.close();
    assert(!queue.ready());
    assert(!queue.live_event(event(1)));
}

}  // namespace

int main() {
    test_snapshot_is_not_visible_before_commit();
    test_replay_abort_discards_every_record();
    test_bounded_backpressure_and_recovery();
    test_transaction_commit_is_all_or_nothing_under_pressure();
    test_advertised_transaction_and_configuration_limits();
    std::cout << "bounded interpretation delivery queue tests passed\n";
    return 0;
}
