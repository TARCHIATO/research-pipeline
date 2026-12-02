#include "FilteredMartingaleEngine.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {

struct Payload final {
    std::uint64_t sequence{};
};

static_assert(std::is_nothrow_copy_assignable_v<Payload>);

}  // namespace

int main() {
    constexpr std::size_t capacity = 1024U;
    constexpr std::uint64_t message_count = 200'000U;
    macro_scale_bridge::SpscBoundedQueue<Payload, capacity> queue{};
    std::atomic<bool> sequence_failure{false};

    std::thread producer([&queue] {
        for (std::uint64_t sequence = 1U; sequence <= message_count; ++sequence) {
            const Payload payload{.sequence = sequence};
            while (!queue.try_push(payload)) {
                std::this_thread::yield();
            }
        }
    });

    std::thread consumer([&queue, &sequence_failure] {
        for (std::uint64_t expected = 1U; expected <= message_count; ++expected) {
            Payload payload{};
            while (!queue.try_pop(payload)) {
                std::this_thread::yield();
            }
            if (payload.sequence != expected) {
                sequence_failure.store(true, std::memory_order_relaxed);
                return;
            }
        }
    });

    producer.join();
    consumer.join();

    Payload trailing{};
    if (sequence_failure.load(std::memory_order_relaxed) ||
        queue.try_pop(trailing)) {
        std::cerr << "SPSC concurrent FIFO validation failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD SPSC concurrent FIFO smoke test: OK (drops="
              << queue.dropped_count() << ")\n";
    return EXIT_SUCCESS;
}

