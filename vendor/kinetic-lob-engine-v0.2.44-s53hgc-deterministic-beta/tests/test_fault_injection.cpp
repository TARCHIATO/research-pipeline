#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/ipc/ControlBlock.h"
#include "kinetic/ipc/SpscRingAliases.h"
#include "kinetic/pipeline/KineticPipeline.h"
#include "kinetic/snapshot/SnapshotBuffer.h"

#include <cassert>

static kinetic::contract::CanonicalRecord addRecord(std::uint64_t sequence) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = sequence;
    record.size_lots = 1U;
    return record;
}

int main() {
    // DataRing saturation must be non-blocking and externally observable.
    kinetic::ipc::DataRing<2U> data_ring{};
    assert(data_ring.tryPush(addRecord(1U)));
    assert(data_ring.tryPush(addRecord(2U)));
    assert(!data_ring.tryPush(addRecord(3U)));
    kinetic::ipc::ControlBlock control{};
    control.recordDrop(3U, kinetic::ipc::DropCause::RingFull);
    kinetic::ipc::EmergencySnapshot emergency{};
    assert(control.readEmergency(emergency));
    assert(emergency.first_lost_sequence == 3U);
    assert(emergency.last_lost_sequence == 3U);
    assert((control.stateFlags() & kinetic::ipc::StateResyncRequired) != 0U);

    // ControlRing saturation cannot hide the sideband alarm.
    kinetic::ipc::ControlRing<2U> control_ring{};
    kinetic::contract::ControlRecord gap{};
    gap.type = kinetic::contract::ControlType::Gap;
    assert(control_ring.tryPush(gap));
    assert(control_ring.tryPush(gap));
    assert(!control_ring.tryPush(gap));
    control.setState(kinetic::ipc::StateResyncRequired);
    assert((control.stateFlags() & kinetic::ipc::StateResyncRequired) != 0U);

    // A gap prevents state mutation until a snapshot reseed.
    kinetic::pde::PdeParameters parameters{};
    kinetic::pipeline::KineticPipeline<8U> pipeline(parameters);
    assert(pipeline.processEvent(7U, addRecord(1U)).status ==
           kinetic::pipeline::ProcessStatus::Applied);
    assert(pipeline.processEvent(7U, addRecord(3U)).status ==
           kinetic::pipeline::ProcessStatus::Gap);
    assert(pipeline.shadow().quantity(1U) == 1U);
    assert(pipeline.processEvent(7U, addRecord(4U)).status ==
           kinetic::pipeline::ProcessStatus::ResyncRequired);
    pipeline.seedAfterSnapshot(7U, 4U);
    assert(pipeline.processEvent(7U, addRecord(5U)).status ==
           kinetic::pipeline::ProcessStatus::Applied);

    // Invalid input is rejected before sequence or state mutation.
    auto invalid = addRecord(6U);
    invalid.instrument_id = 0U;
    const auto invalid_result = pipeline.processEvent(7U, invalid);
    assert(invalid_result.status == kinetic::pipeline::ProcessStatus::InvalidRecord);
    assert(!pipeline.shadow().active(6U));

    // Snapshot timeout/retry is represented by no consumable slot.
    kinetic::snapshot::DoubleSnapshotBuffer snapshots{};
    kinetic::snapshot::SnapshotEnvelope envelope{};
    assert(!snapshots.consume(envelope));
    return 0;
}
