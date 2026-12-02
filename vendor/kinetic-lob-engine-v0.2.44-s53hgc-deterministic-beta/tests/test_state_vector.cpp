#include "kinetic/replay/ReplayHarness.h"

#include <array>
#include <cassert>
#include <cstdint>

static kinetic::contract::CanonicalRecord add(
    const std::uint64_t sequence, const std::uint64_t order_id,
    const std::int32_t price, const std::uint64_t quantity,
    const kinetic::contract::Side side) {
    kinetic::contract::CanonicalRecord record{};
    record.kinetic_sequence = sequence;
    record.feed_sequence = sequence;
    record.instrument_id = 42U;
    record.price_ticks = price;
    record.order_id = order_id;
    record.size_lots = quantity;
    record.event_type = kinetic::contract::EventType::Add;
    record.side = side;
    return record;
}

static kinetic::pde::PdeParameters parameters() {
    kinetic::pde::PdeParameters value{};
    value.dx = 1.0F;
    return value;
}

int main() {
    std::array records{
        add(1U, 20U, 12, 2U, kinetic::contract::Side::Ask),
        add(2U, 10U, 11, 3U, kinetic::contract::Side::Bid),
    };
    kinetic::replay::ReplayHarness<8U> first(parameters());
    kinetic::replay::ReplayHarness<8U> second(parameters());
    assert(first.replay(7U, records).ok());
    assert(second.replay(7U, records).ok());

    const auto first_state = first.stateVector();
    const auto second_state = second.stateVector();
    assert(first_state == second_state);
    assert(first_state.digest == second_state.digest);
    assert(first_state.active_count == 2U);
    assert(first_state.orders[0].order_id == 10U);
    assert(first_state.orders[1].order_id == 20U);
    assert(first_state.grid_mass[139U] == 3.0F);
    assert(first_state.grid_mass[140U] == 2.0F);
    return 0;
}
