#include "FilteredMartingaleEngine.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>

int main() {
    using namespace macro_scale_bridge;
    constexpr std::size_t ticks_after_wrap = 2'048U;
    constexpr std::size_t total_ticks = kHistoryCapacity + ticks_after_wrap;

    auto engine = std::make_unique<FilteredMartingaleEngine>();
    MacroSignal final_signal{};
    for (std::size_t index = 0U; index < total_ticks; ++index) {
        const double price_offset =
            static_cast<double>(index % 2'003U) * 0.000001;
        const KineticState tick{
            .mid_price = 100.0 + price_offset,
            .rho_bid = 1.1,
            .rho_ask = 1.0,
            .tr_sigma_lob = 20.0,
            .implied_vol = 0.2,
            .timestamp_ns = static_cast<std::int64_t>(index + 1U) *
                            1'000'000LL,
        };
        final_signal = engine->on_tick(tick);

        if (index >= kWarmupTicks && (index & 0xFFFFU) == 0U &&
            (!std::isfinite(final_signal.discrepancy) ||
             !std::isfinite(final_signal.sigma_realized))) {
            std::cerr << "non-finite metric during history wrap-around\n";
            return EXIT_FAILURE;
        }
    }

    const auto diagnostics = engine->diagnostics();
    if (engine->history_size() != kHistoryCapacity ||
        diagnostics.accepted_ticks != total_ticks ||
        diagnostics.rejected_ticks != 0U ||
        final_signal.status != EngineStatus::READY ||
        !std::isfinite(final_signal.discrepancy) ||
        !std::isfinite(final_signal.sigma_realized)) {
        std::cerr << "history ring wrap-around validation failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "FMD history wrap-around smoke test: OK (ticks="
              << total_ticks << ")\n";
    return EXIT_SUCCESS;
}
