#include "FilteredMartingaleEngine.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {

struct Payload final {
    std::uint64_t sequence{};
};

}  // namespace

int main() {
    constexpr std::size_t capacity = 8U;
    constexpr std::uint64_t cycles = 125'000U;
    macro_scale_bridge::SpscBoundedQueue<Payload, capacity> queue{};

    for (std::uint64_t cycle = 0U; cycle < cycles; ++cycle) {
        const auto base = cycle * capacity;
        for (std::uint64_t offset = 0U; offset < capacity; ++offset) {
            if (!queue.try_push(Payload{.sequence = base + offset})) {
                std::cerr << "queue rejected an item before reaching capacity\n";
                return EXIT_FAILURE;
            }
        }
        if (queue.try_push(Payload{.sequence = base + capacity})) {
            std::cerr << "queue accepted an item beyond capacity\n";
            return EXIT_FAILURE;
        }
        for (std::uint64_t offset = 0U; offset < capacity; ++offset) {
            Payload value{};
            if (!queue.try_pop(value) || value.sequence != base + offset) {
                std::cerr << "FIFO failure after physical ring wrap-around\n";
                return EXIT_FAILURE;
            }
        }
    }

    Payload trailing{};
    if (queue.try_pop(trailing) || queue.dropped_count() != cycles) {
        std::cerr << "queue diagnostics mismatch after wrap-around stress\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD SPSC physical wrap-around smoke test: OK\n";
    return EXIT_SUCCESS;
}
