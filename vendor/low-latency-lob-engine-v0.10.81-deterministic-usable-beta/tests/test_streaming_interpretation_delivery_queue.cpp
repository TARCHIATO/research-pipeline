#include <atomic>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

#include "core/StreamingInterpretationDeliveryQueue.h"

namespace {

using namespace core;
using namespace core::interpretation;

InterpretationSnapshotHeader header(std::uint64_t orders) {
    InterpretationSnapshotHeader value{};
    value.active_order_count = orders;
    return value;
}

void test_records_stream_before_commit() {
    StreamingInterpretationDeliveryQueue queue({4, 100, 0});
    assert(queue.begin_snapshot(header(1)));
    StreamingDeliveryCommand record{};
    assert(queue.try_pop(record));
    assert(record.record.type == DeliveryRecordType::SnapshotBegin);
    const auto id = record.transaction_id;
    assert(id != 0);
    assert(queue.snapshot_order(InterpretationOrder{}));
    assert(queue.try_pop(record));
    assert(record.record.type == DeliveryRecordType::SnapshotOrder);
    assert(record.transaction_id == id);
    assert(queue.commit_snapshot());
    assert(queue.try_pop(record));
    assert(record.record.type == DeliveryRecordType::SnapshotCommit);
    assert(record.transaction_id == id);
}

void test_transaction_can_exceed_ring_capacity() {
    constexpr std::uint64_t order_count = 2000;
    StreamingInterpretationDeliveryQueue queue({2, order_count + 2, 1000});
    std::atomic<std::uint64_t> records{0};
    std::thread consumer([&] {
        StreamingDeliveryCommand command{};
        while (records.load(std::memory_order_acquire) < order_count + 2) {
            if (queue.try_pop(command)) {
                assert(command.type == StreamingDeliveryCommandType::Record);
                records.fetch_add(1, std::memory_order_release);
            } else {
                std::this_thread::yield();
            }
        }
    });
    assert(queue.begin_snapshot(header(order_count)));
    for (std::uint64_t id = 1; id <= order_count; ++id) {
        InterpretationOrder order{};
        order.order_id = id;
        assert(queue.snapshot_order(order));
    }
    assert(queue.commit_snapshot());
    consumer.join();
    assert(records.load() == order_count + 2);
    assert(queue.status().producer_waits > 0);
    assert(queue.status().producer_timeouts == 0);
}

void test_reserved_abort_slot_survives_full_ring() {
    StreamingInterpretationDeliveryQueue queue({2, 10, 0});
    assert(queue.begin_snapshot(header(3)));
    InterpretationOrder order{};
    order.order_id = 1;
    assert(queue.snapshot_order(order));
    order.order_id = 2;
    assert(!queue.snapshot_order(order));
    queue.abort_snapshot();
    assert(!queue.failed());
    assert(queue.queued_records() == 3);

    std::vector<StreamingDeliveryCommandType> commands;
    StreamingDeliveryCommand command{};
    while (queue.try_pop(command)) commands.push_back(command.type);
    assert((commands == std::vector<StreamingDeliveryCommandType>{
        StreamingDeliveryCommandType::Record,
        StreamingDeliveryCommandType::Record,
        StreamingDeliveryCommandType::AbortTransaction}));
    const auto status = queue.status();
    assert(status.transactions_aborted == 1);
    assert(status.abort_commands == 1);
    assert(status.producer_timeouts == 1);
}

}  // namespace

int main() {
    test_records_stream_before_commit();
    test_transaction_can_exceed_ring_capacity();
    test_reserved_abort_slot_survives_full_ring();
    std::cout << "streaming interpretation delivery queue tests passed\n";
    return 0;
}
