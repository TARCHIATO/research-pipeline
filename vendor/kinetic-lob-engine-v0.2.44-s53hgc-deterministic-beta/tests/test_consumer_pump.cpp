#include "kinetic/ipc/ConsumerPump.h"

#include <array>
#include <cassert>
#include <cstdint>

static kinetic::contract::CanonicalRecord record(
    const std::uint64_t sequence, const kinetic::contract::EventType type,
    const std::uint64_t order_id, const std::uint64_t quantity) {
    kinetic::contract::CanonicalRecord value{};
    value.kinetic_sequence = sequence;
    value.feed_sequence = sequence;
    value.instrument_id = 42U;
    value.price_ticks = 10;
    value.order_id = order_id;
    value.size_lots = quantity;
    value.event_type = type;
    value.side = kinetic::contract::Side::Bid;
    return value;
}

static kinetic::snapshot::SnapshotData snapshot() {
    kinetic::snapshot::SnapshotData value{};
    value.session_id = 7U;
    value.snapshot_sequence = 100U;
    value.origin_tick = -128;
    value.rho.fill(0.1F);
    return value;
}

static kinetic::pde::PdeParameters parameters() {
    kinetic::pde::PdeParameters value{};
    value.dx = 1.0F;
    return value;
}

int main() {
    using Data = kinetic::ipc::DataRing<8U>;
    using Controls = kinetic::ipc::ControlRing<8U>;
    using Pipeline = kinetic::pipeline::KineticPipeline<8U>;
    Data data{};
    Controls controls{};
    kinetic::ipc::ControlBlock block{};
    Pipeline pipeline(parameters());
    kinetic::ipc::ConsumerPump<8U, 8U, 8U> pump(data, controls, block, pipeline, 7U);

    assert(data.tryPush(record(1U, kinetic::contract::EventType::Add, 10U, 5U)));
    auto result = pump.poll(4U);
    assert(result.applied_records == 1U);
    assert(pipeline.shadow().quantity(10U) == 5U);

    kinetic::contract::ControlRecord gap{};
    gap.type = kinetic::contract::ControlType::Gap;
    gap.session_id = 7U;
    gap.first_sequence = 2U;
    gap.last_sequence = 3U;
    assert(controls.tryPush(gap));
    assert(data.tryPush(record(4U, kinetic::contract::EventType::Execute, 10U, 1U)));
    result = pump.poll(4U);
    assert(result.control_records == 1U);
    assert(result.suppressed_records == 1U);
    assert(pump.state() == kinetic::ipc::ConsumerState::ResyncRequired);
    assert((block.stateFlags() & kinetic::ipc::StateResyncRequired) != 0U);
    assert(pipeline.shadow().quantity(10U) == 5U);

    std::array seed_records{
        record(1U, kinetic::contract::EventType::Add, 10U, 5U),
    };
    assert(pump.restoreFromSnapshot(snapshot(), seed_records));
    assert(pump.state() == kinetic::ipc::ConsumerState::Running);
    assert(pump.sessionId() == 7U);
    assert((block.stateFlags() & kinetic::ipc::StateResyncRequired) == 0U);
    assert(data.tryPush(record(101U, kinetic::contract::EventType::Execute, 10U, 1U)));
    result = pump.poll(1U);
    assert(result.applied_records == 1U);
    assert(pipeline.shadow().quantity(10U) == 4U);

    kinetic::contract::ControlRecord shutdown{};
    shutdown.type = kinetic::contract::ControlType::Shutdown;
    assert(controls.tryPush(shutdown));
    assert(pump.poll(1U).state == kinetic::ipc::ConsumerState::Stopped);
    assert((block.stateFlags() & kinetic::ipc::StateShutdown) != 0U);
    return 0;
}
