#include "kinetic/ipc/SharedMemoryRegion.h"
#include "kinetic/ipc/SpscRingAliases.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <new>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

int main() {
    using Ring = kinetic::ipc::DataRing<1024U>;
    char name[64]{};
    const int written = std::snprintf(name, sizeof(name), "/kinetic-%d", getpid());
    assert(written > 0 && static_cast<std::size_t>(written) < sizeof(name));

    kinetic::ipc::SharedMemoryRegion region{};
    if (!region.create(name, sizeof(Ring))) {
        std::perror("SharedMemoryRegion::create");
        return 77;
    }
    auto* ring = new (region.address()) Ring();
    constexpr std::uint64_t count = 1000U;
    const pid_t child = ::fork();
    assert(child >= 0);
    if (child == 0) {
        kinetic::contract::CanonicalRecord received{};
        for (std::uint64_t expected = 1U; expected <= count; ++expected) {
            while (!ring->tryPop(received)) {
                ::sched_yield();
            }
            if (received.kinetic_sequence != expected) {
                _exit(2);
            }
        }
        _exit(0);
    }

    kinetic::contract::CanonicalRecord record{};
    record.feed_sequence = 1U;
    record.instrument_id = 42U;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = kinetic::contract::Side::Bid;
    record.order_id = 99U;
    record.size_lots = 1U;
    for (std::uint64_t sequence = 1U; sequence <= count; ++sequence) {
        record.kinetic_sequence = sequence;
        while (!ring->tryPush(record)) {
            ::sched_yield();
        }
    }

    int status = 0;
    assert(::waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    ring->~Ring();
    region.close();
    assert(::shm_unlink(name) == 0);
    return 0;
}
