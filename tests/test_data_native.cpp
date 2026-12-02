#include "../scenarios/native_fixture.hpp"
#include "research/features.hpp"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
namespace {
using namespace research;
using namespace research::qualification;
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void exercise(std::int64_t origin, std::int64_t lot) {
    auto source = std::make_unique<NativeFixture>();
    auto config = native_bridge_config();
    config.price_origin = {origin};
    config.lot_size = {lot};
    auto bridge = std::make_unique<NativeBookBridge<64>>(config);
    auto m2 =
        std::make_unique<kinetic::pipeline::KineticPipeline<64>>(kinetic::pde::PdeParameters{});
    NativeSnapshot<64> snapshot;
    CHECK(source->snapshot(snapshot));
    CHECK(bridge->bootstrap(*m2, snapshot, {1'000'000'005}) == Status::ok);
    CHECK(bridge->apply(*m2, source->consume(), {1'000'000'005}) == Status::ok);
    data::FeatureEngine features({config.tick_size, {20'000'000}});
    std::uint64_t sequence{};
    double previous_bid{}, previous_ask{}, expected_flow{};
    const auto verify = [&](Time time, bool reset) {
        std::array<kinetic::shadow::OrderState, 64> orders{};
        std::array<data::BookLevel, 64> levels{};
        std::size_t size{};
        CHECK(m2->shadow().copyActive(orders, size));
        double total_bid{}, total_ask{};
        for (std::size_t i = 0; i < size; ++i) {
            const auto& o = orders[i];
            const auto side = o.side == kinetic::contract::Side::Bid ? Side::buy : Side::sell;
            levels[i] = {side,
                         {(origin + o.price_ticks) * config.tick_size.value},
                         {static_cast<std::int64_t>(o.quantity) * lot}};
            (side == Side::buy ? total_bid : total_ask) += static_cast<double>(o.quantity);
        }
        const auto native = m2->features();
        CHECK(native.valid && native.bid_depth == total_bid && native.ask_depth == total_ask);
        if (reset)
            expected_flow = 0;
        else
            expected_flow += total_bid - previous_bid - total_ask + previous_ask;
        CHECK(native.ofi == expected_flow);
        CHECK(std::abs(native.imbalance - (total_bid - total_ask) / (total_bid + total_ask)) <
              1e-6);
        previous_bid = total_bid;
        previous_ask = total_ask;
        auto q = bridge->quote(++sequence, source->latest(), time);
        const auto ref = data::top_from_levels(std::span(levels).first(size), q.value.stamp);
        CHECK(static_cast<bool>(q) == static_cast<bool>(ref));
        if (!q) {
            features.invalidate();
            return data::FeatureState{};
        }
        CHECK(q.value == ref.value);
        // Native quote.full_snapshot means a full BBO image on every call.
        // This adapter derives flow resets from bootstrap, not that BBO flag.
        q.value.stamp.full_snapshot = reset;
        const auto f = features.observe(q.value, time);
        CHECK(f);
        return f.value;
    };
    CHECK(verify({1'000'000'005}, true).ofi_event.value == 0);
    auto event = source->cancel(true, 200, {1'001'000'000});
    CHECK(bridge->apply(*m2, event, {1'001'000'005}) == Status::ok);
    CHECK(verify({1'001'000'005}, false).ofi_event.value == -200);
    event = source->execute(false, 20, {1'002'000'000});
    CHECK(bridge->apply(*m2, event, {1'002'000'005}) == Status::ok);
    CHECK(verify({1'002'000'005}, false).ofi_event.value == 20);
    event = source->add_level(true, 9998, 50, {1'003'000'000});
    CHECK(bridge->apply(*m2, event, {1'003'000'005}) == Status::ok);
    const auto deeper = verify({1'003'000'005}, false);
    CHECK(deeper.ofi_event.value == 0 && deeper.quote.bid_size.value == 800);
    CHECK(m2->features().bid_depth * static_cast<double>(lot) == 850);
    event = source->replace(true, 10000, 600, {1'004'000'000});
    CHECK(bridge->apply(*m2, event, {1'004'000'005}) == Status::ok);
    CHECK(verify({1'004'000'005}, false).ofi_event.value == 600);
    event = source->replace(false, 10002, 100, {1'005'000'000});
    CHECK(bridge->apply(*m2, event, {1'005'000'005}) == Status::ok);
    CHECK(verify({1'005'000'005}, false).ofi_event.value == 80);
    // Explicit new generation permits a new grid origin and seeds stock only.
    config.destination.generation = 2;
    config.price_origin.value += 7;
    origin += 7;
    CHECK(source->snapshot(snapshot));
    bridge = std::make_unique<NativeBookBridge<64>>(config);
    CHECK(bridge->bootstrap(*m2, snapshot, {1'006'000'005}) == Status::ok);
    CHECK(bridge->apply(*m2, source->consume(), {1'006'000'005}) == Status::ok);
    sequence = 0;
    CHECK(verify({1'006'000'005}, true).ofi_since_snapshot.value == 0);
    event = source->erase(false, {1'007'000'000});
    CHECK(bridge->apply(*m2, event, {1'007'000'005}) == Status::ok);
    CHECK(verify({1'007'000'005}, false).status == Status::unavailable);
    CHECK(!features.current({1'007'000'005}));
}
} // namespace
int main() {
    try {
        for (const std::int64_t origin : {10000, 10007})
            for (const std::int64_t lot : {1, 2})
                exercise(origin, lot);
        std::cout << "native_features: " << checks << " checks\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
