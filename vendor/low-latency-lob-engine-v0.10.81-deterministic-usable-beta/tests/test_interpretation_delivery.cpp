#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "core/InterpretationDelivery.h"

namespace {

using namespace core;
using namespace core::interpretation;

class RecordingSink final : public InterpretationDeliverySink {
public:
    bool begin_snapshot(const InterpretationSnapshotHeader&) noexcept override {
        calls.emplace_back("snapshot.begin");
        return accept;
    }
    bool snapshot_instrument(const InterpretationInstrument&) noexcept override {
        calls.emplace_back("snapshot.instrument");
        return accept;
    }
    bool snapshot_order(const InterpretationOrder&) noexcept override {
        calls.emplace_back("snapshot.order");
        return accept;
    }
    bool commit_snapshot() noexcept override {
        calls.emplace_back("snapshot.commit");
        return accept;
    }
    void abort_snapshot() noexcept override {
        calls.emplace_back("snapshot.abort");
    }
    bool begin_replay(const InterpretationControlResponse&) noexcept override {
        calls.emplace_back("replay.begin");
        return accept;
    }
    bool replay_event(const InterpretationEvent&) noexcept override {
        calls.emplace_back("replay.event");
        return accept;
    }
    bool commit_replay() noexcept override {
        calls.emplace_back("replay.commit");
        return accept;
    }
    void abort_replay() noexcept override {
        calls.emplace_back("replay.abort");
    }
    bool live_event(const InterpretationEvent&) noexcept override {
        calls.emplace_back("live.event");
        return accept;
    }
    void close() noexcept override { calls.emplace_back("close"); }

    bool accept = true;
    std::vector<std::string> calls;
};

void test_snapshot_and_live_commit_order() {
    RecordingSink sink;
    InterpretationDeliveryCoordinator delivery(&sink);
    InterpretationSnapshotHeader header{};
    InterpretationInstrument instrument{};
    InterpretationOrder order{};
    InterpretationEvent event{};

    assert(delivery.deliver_stream(FrameType::SnapshotHeader, header));
    assert(delivery.deliver_stream(FrameType::SnapshotInstrument, instrument));
    assert(delivery.deliver_stream(FrameType::SnapshotOrder, order));
    assert(delivery.status().state == DeliveryState::Snapshot);
    assert(delivery.deliver_stream(FrameType::SnapshotEnd, std::monostate{}));
    assert(delivery.deliver_stream(FrameType::Event, event));
    assert((sink.calls == std::vector<std::string>{
        "snapshot.begin", "snapshot.instrument", "snapshot.order",
        "snapshot.commit", "live.event"}));
    assert(delivery.status().snapshot_transactions == 1);
    assert(delivery.status().snapshot_records == 2);
    assert(delivery.status().snapshot_commits == 1);
    assert(delivery.status().live_events == 1);
}

void test_replay_transaction() {
    RecordingSink sink;
    InterpretationDeliveryCoordinator delivery(&sink);
    InterpretationControlResponse response{};
    response.status = ControlResponseStatus::ReplayAvailable;

    assert(delivery.begin_replay(response));
    assert(delivery.replay_event(InterpretationEvent{}));
    assert(delivery.replay_event(InterpretationEvent{}));
    assert(delivery.commit_replay());
    assert((sink.calls == std::vector<std::string>{
        "replay.begin", "replay.event", "replay.event", "replay.commit"}));
    assert(delivery.status().state == DeliveryState::Idle);
    assert(delivery.status().replay_transactions == 1);
    assert(delivery.status().replay_events == 2);
    assert(delivery.status().replay_commits == 1);
}

void test_rejection_aborts_and_sticks_until_reset() {
    RecordingSink sink;
    InterpretationDeliveryCoordinator delivery(&sink);
    assert(delivery.deliver_stream(
        FrameType::SnapshotHeader, InterpretationSnapshotHeader{}));
    sink.accept = false;
    assert(!delivery.deliver_stream(
        FrameType::SnapshotOrder, InterpretationOrder{}));
    assert(delivery.status().state == DeliveryState::Failed);
    assert(delivery.status().last_error == DeliveryError::SinkRejected);
    assert(delivery.status().snapshot_aborts == 1);
    assert(!delivery.deliver_stream(FrameType::Event, InterpretationEvent{}));

    sink.accept = true;
    delivery.reset();
    assert(delivery.deliver_stream(FrameType::Event, InterpretationEvent{}));
    assert((sink.calls == std::vector<std::string>{
        "snapshot.begin", "snapshot.order", "snapshot.abort", "live.event"}));
}

void test_invalid_transition_and_close_fail_closed() {
    RecordingSink sink;
    InterpretationDeliveryCoordinator delivery(&sink);
    assert(!delivery.deliver_stream(
        FrameType::SnapshotOrder, InterpretationOrder{}));
    assert(delivery.status().last_error == DeliveryError::InvalidTransition);
    assert(delivery.status().failures == 1);
    delivery.reset();

    InterpretationControlResponse unavailable{};
    unavailable.status = ControlResponseStatus::ReplayUnavailable;
    assert(!delivery.begin_replay(unavailable));
    delivery.reset();
    delivery.close();
    assert(delivery.status().state == DeliveryState::Closed);
    assert(!delivery.deliver_stream(FrameType::Event, InterpretationEvent{}));
    assert(delivery.status().last_error == DeliveryError::Closed);
    assert(sink.calls.back() == "close");
}

void test_disabled_delivery_still_validates_lifecycle() {
    InterpretationDeliveryCoordinator delivery;
    assert(delivery.deliver_stream(
        FrameType::SnapshotHeader, InterpretationSnapshotHeader{}));
    assert(delivery.deliver_stream(FrameType::SnapshotEnd, std::monostate{}));
    assert(delivery.deliver_stream(FrameType::Event, InterpretationEvent{}));
    assert(delivery.status().snapshot_commits == 1);
    assert(delivery.status().live_events == 1);
}

}  // namespace

int main() {
    test_snapshot_and_live_commit_order();
    test_replay_transaction();
    test_rejection_aborts_and_sticks_until_reset();
    test_invalid_transition_and_close_fail_closed();
    test_disabled_delivery_still_validates_lifecycle();
    std::cout << "interpretation delivery tests passed\n";
    return 0;
}
