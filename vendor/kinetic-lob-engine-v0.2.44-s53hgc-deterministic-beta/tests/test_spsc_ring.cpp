#include "kinetic/contract/CanonicalRecord.h"
#include "kinetic/ipc/ControlBlock.h"
#include "kinetic/ipc/SpscRing.h"
#include "kinetic/ipc/SpscRingAliases.h"

#include <cassert>
#include <cstdint>

int main() {
    kinetic::ipc::DataRing<4U> ring{};
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = 1U;
    record.feed_sequence = 1U;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = 99U;

    assert(ring.tryPush(record));
    assert(ring.size() == 1U);
    kinetic::contract::CanonicalRecord received{};
    assert(ring.tryPop(received));
    assert(received.kinetic_sequence == 1U);
    assert(ring.size() == 0U);

    for (std::uint64_t sequence = 1U; sequence <= 4U; ++sequence) {
        record.kinetic_sequence = sequence;
        assert(ring.tryPush(record));
    }
    record.kinetic_sequence = 5U;
    assert(!ring.tryPush(record));
    assert(ring.size() == 4U);
    for (std::uint64_t sequence = 1U; sequence <= 4U; ++sequence) {
        assert(ring.tryPop(received));
        assert(received.kinetic_sequence == sequence);
    }
    assert(!ring.tryPop(received));

    kinetic::ipc::ControlRing<2U> control_ring{};
    kinetic::contract::ControlRecord control_record{};
    control_record.type = kinetic::contract::ControlType::Gap;
    assert(control_ring.tryPush(control_record));
    kinetic::contract::ControlRecord control_received{};
    assert(control_ring.tryPop(control_received));
    assert(control_received.type == kinetic::contract::ControlType::Gap);

    kinetic::ipc::ControlBlock control{};
    control.recordDrop(5U, kinetic::ipc::DropCause::RingFull);
    control.recordDrop(6U, kinetic::ipc::DropCause::RingFull);
    control.setState(kinetic::ipc::StateStale);
    control.setState(kinetic::ipc::StateResyncRequired);
    assert((control.stateFlags() & kinetic::ipc::StateStale) != 0U);
    assert((control.stateFlags() & kinetic::ipc::StateResyncRequired) != 0U);
    kinetic::ipc::EmergencySnapshot emergency{};
    assert(control.readEmergency(emergency));
    assert(emergency.first_lost_sequence == 5U);
    assert(emergency.last_lost_sequence == 6U);
    assert(emergency.dropped_count == 2U);
    assert(control.heartbeatTsc() == 0U);
    control.heartbeat(1234U);
    assert(control.heartbeatTsc() == 1234U);
    return 0;
}
