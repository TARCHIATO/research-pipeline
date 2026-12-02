#include "FilteredMartingaleEngine.h"

#include <cstdlib>
#include <iostream>
#include <memory>

int main() {
    using macro_scale_bridge::KineticState;
    using macro_scale_bridge::KineticStateQueue;
    using macro_scale_bridge::kQueueCapacity;

    auto queue = std::make_unique<KineticStateQueue>();
    const KineticState first{
        .mid_price = 100.0,
        .rho_bid = 2.0,
        .rho_ask = 1.0,
        .tr_sigma_lob = 0.5,
        .implied_vol = 0.2,
        .timestamp_ns = 1'000'000'000LL,
    };

    if (!queue->try_push(first)) {
        return EXIT_FAILURE;
    }

    KineticState output{};
    if (!queue->try_pop(output) || output.timestamp_ns != first.timestamp_ns ||
        output.mid_price != first.mid_price || queue->try_pop(output)) {
        return EXIT_FAILURE;
    }

    for (std::size_t index = 0U; index < kQueueCapacity; ++index) {
        KineticState item{};
        item.timestamp_ns = static_cast<std::int64_t>(index);
        if (!queue->try_push(item)) {
            return EXIT_FAILURE;
        }
    }

    if (queue->try_push(first) || queue->dropped_count() != 1U) {
        return EXIT_FAILURE;
    }

    for (std::size_t index = 0U; index < kQueueCapacity; ++index) {
        if (!queue->try_pop(output) ||
            output.timestamp_ns != static_cast<std::int64_t>(index)) {
            return EXIT_FAILURE;
        }
    }

    std::cout << "FMD " << macro_scale_bridge::library_version()
              << " contracts and SPSC smoke test: OK\n";
    return EXIT_SUCCESS;
}

