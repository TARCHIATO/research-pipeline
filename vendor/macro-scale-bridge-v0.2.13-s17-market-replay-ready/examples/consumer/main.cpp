#include <FilteredMartingaleEngine.h>

#include <memory>
#include <string_view>

int main() {
    namespace msb = macro_scale_bridge;
    auto engine = std::make_unique<msb::FilteredMartingaleEngine>();
    const msb::KineticState tick{
        .mid_price = 100.0,
        .rho_bid = 1.1,
        .rho_ask = 1.0,
        .tr_sigma_lob = 20.0,
        .implied_vol = 0.2,
        .timestamp_ns = 1'000'000LL,
    };
    const auto signal = engine->on_tick(tick);
    const std::string_view version = msb::library_version();

    return signal.status == msb::EngineStatus::NOT_READY &&
                   engine->history_size() == 1U && !version.empty()
               ? 0
               : 1;
}
