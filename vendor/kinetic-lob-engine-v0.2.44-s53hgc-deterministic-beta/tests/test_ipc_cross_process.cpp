#include "kinetic/ipc/MappedIpcRegion.h"

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <sched.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

int main() {
    using Region = kinetic::ipc::MappedIpcRegion<8U, 8U>;
    const std::size_t bytes = Region::requiredBytes();
    assert(bytes != 0U);
    void* mapping = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                           MAP_ANONYMOUS | MAP_SHARED, -1, 0);
    if (mapping == MAP_FAILED) {
        return 77;
    }

    Region producer{};
    assert(producer.initialize(mapping, bytes, 7U, 1U));
    const pid_t child = ::fork();
    assert(child >= 0);
    if (child == 0) {
        Region consumer{};
        if (!consumer.attach(mapping, bytes)) {
            _exit(2);
        }
        kinetic::contract::CanonicalRecord data{};
        kinetic::contract::ControlRecord control{};
        for (;;) {
            if (consumer.data()->tryPop(data) &&
                data.kinetic_sequence == 44U) {
                break;
            }
            ::sched_yield();
        }
        for (;;) {
            if (consumer.control()->tryPop(control) &&
                control.type == kinetic::contract::ControlType::SnapshotReady) {
                break;
            }
            ::sched_yield();
        }
        _exit(0);
    }

    kinetic::contract::CanonicalRecord data{};
    data.kinetic_sequence = 44U;
    data.feed_sequence = 44U;
    data.instrument_id = 42U;
    data.event_type = kinetic::contract::EventType::Add;
    data.side = kinetic::contract::Side::Bid;
    data.order_id = 99U;
    data.size_lots = 3U;
    kinetic::contract::ControlRecord control{};
    control.type = kinetic::contract::ControlType::SnapshotReady;
    control.session_id = 7U;
    assert(producer.data()->tryPush(data));
    assert(producer.control()->tryPush(control));

    int status = 0;
    assert(::waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    producer.destroy();
    assert(::munmap(mapping, bytes) == 0);
    return 0;
}
