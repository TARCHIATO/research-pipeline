#include "kinetic/ipc/IpcAbi.h"
#include "kinetic/ipc/MappedIpcRegion.h"
#include "kinetic/ipc/SharedMemoryRegion.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

int main() {
    using Region = kinetic::ipc::MappedIpcRegion<8U, 8U>;
    const std::size_t bytes = Region::requiredBytes();
    char name[64]{};
    const int written = std::snprintf(name, sizeof(name), "/kinetic-abi-%d",
                                      static_cast<int>(::getpid()));
    assert(written > 0 && static_cast<std::size_t>(written) < sizeof(name));

    kinetic::ipc::SharedMemoryRegion producer_memory{};
    if (!producer_memory.create(name, bytes)) {
        return 77;
    }
    Region producer{};
    assert(producer.initialize(producer_memory.address(), bytes, 7U, 1U));

    kinetic::ipc::SharedMemoryRegion consumer_memory{};
    assert(consumer_memory.open(name, bytes));
    Region consumer{};
    assert(consumer.attach(consumer_memory.address(), bytes));
    assert(kinetic::ipc::validateIpcHeader(
               *consumer.header(), consumer_memory.size()) ==
           kinetic::ipc::IpcAbiStatus::Valid);

    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = 1U;
    record.feed_sequence = 1U;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = 99U;
    record.size_lots = 3U;
    assert(producer.data()->tryPush(record));
    kinetic::contract::CanonicalRecord received{};
    assert(consumer.data()->tryPop(received));
    assert(received.order_id == 99U && received.size_lots == 3U);

    consumer_memory.close();
    producer.destroy();
    producer_memory.close();
    assert(::shm_unlink(name) == 0);

    kinetic::ipc::SharedMemoryRegion invalid{};
    assert(!invalid.create(nullptr, bytes));
    assert(!invalid.open(name, bytes));
    return 0;
}
