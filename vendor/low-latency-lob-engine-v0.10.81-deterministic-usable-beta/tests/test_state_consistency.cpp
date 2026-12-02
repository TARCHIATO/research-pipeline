#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>

#include "core/LobEngine.h"

namespace {

void require_valid(const LobEngine& engine, std::size_t orders,
                   std::size_t levels) {
    const auto report = engine.check_consistency();
    assert(report.valid());
    assert(report.indexed_orders == orders);
    assert(report.book_orders == orders);
    assert(report.price_levels == levels);
}

void test_checked_intrusive_queue_rejects_corruption() {
    Order first{};
    Order second{};
    OrderQueue queue;
    queue.push_back(&first);
    queue.push_back(&second);

    std::size_t visits = 0;
    assert(queue.for_each_checked(2, [&](const Order&) { ++visits; }));
    assert(visits == 2);

    second.prev = nullptr;
    assert(!queue.for_each_checked(2, [](const Order&) {}));
    second.prev = &first;
    second.next = &first;
    assert(!queue.for_each_checked(2, [](const Order&) {}));
}

void test_legacy_mutations_preserve_invariants() {
    LobEngine engine(4, 4);
    constexpr char symbol[8] = {'T', 'E', 'S', 'T', ' ', ' ', ' ', ' '};
    constexpr uint64_t maximum = std::numeric_limits<uint64_t>::max();
    constexpr uint64_t huge = 9'000'000'000ULL;

    engine.on_add_order(maximum, 'B', 100, symbol, 1'250'000);
    engine.on_add_order(huge, 'B', 200, symbol, 1'250'000);
    engine.on_add_order(7, 'S', 300, symbol, 1'260'000);
    require_valid(engine, 3, 2);

    // Every invalid legacy call must leave both the index and FIFO membership
    // unchanged, even though these compatibility helpers return void.
    engine.on_add_order(maximum, 'S', 999, symbol, 1'000'000);
    engine.on_add_order(8, 'Z', 100, symbol, 1'250'000);
    engine.on_add_order(8, 'B', 0, symbol, 1'250'000);
    engine.on_order_executed(maximum, 0);
    engine.on_order_executed(maximum, 101);
    engine.on_order_cancel(huge, 0);
    engine.on_order_cancel(huge, 201);
    engine.on_order_replace(maximum, huge, 50, 1'255'000);
    engine.on_order_replace(maximum, 8, 0, 1'255'000);
    require_valid(engine, 3, 2);
    assert(engine.get_order_shares(maximum) == 100);
    assert(engine.get_order_shares(huge) == 200);

    engine.on_order_cancel(huge, 50);
    engine.on_order_replace(maximum, 8, 125, 1'255'000);
    require_valid(engine, 3, 3);
    assert(engine.get_order_shares(maximum) == 0);
    assert(engine.get_order_shares(8) == 125);
    assert(engine.get_order_shares(huge) == 150);

    engine.on_order_delete(7);
    engine.on_order_executed(huge, 150);
    engine.on_order_delete(8);
    require_valid(engine, 0, 0);
}

void test_capacity_rejection_keeps_existing_state_consistent() {
    LobEngine engine(2, 2);
    constexpr char symbol[8] = {'C', 'A', 'P', ' ', ' ', ' ', ' ', ' '};
    engine.on_add_order(1, 'B', 10, symbol, 100);
    engine.on_add_order(UINT64_MAX, 'S', 20, symbol, 110);
    require_valid(engine, 2, 2);

    engine.on_add_order(3, 'B', 30, symbol, 90);
    assert(engine.get_order_shares(3) == 0);
    require_valid(engine, 2, 2);
}

void test_snapshot_restore_accepts_opaque_ids() {
    LobEngine engine(3, 3);
    uint64_t ticker = 0;
    constexpr char symbol[8] = {'S', 'N', 'A', 'P', ' ', ' ', ' ', ' '};
    std::memcpy(&ticker, symbol, sizeof(ticker));

    assert(engine.restore_instrument({0, ticker, 'T', 0, 0}));
    assert(!engine.restore_instrument({1, ticker, 'T', 0, 0}));
    assert(!engine.restore_order({1, 1'000'000, 0, 0, 'B', {}}));
    assert(!engine.restore_order({2, 1'000'000, 10, 0, 'Z', {}}));
    assert(!engine.restore_order({3, 1'000'000, 10, 1, 'B', {}}));
    assert(engine.restore_order({UINT64_MAX, 1'000'000, 10, 0, 'B', {}}));
    assert(engine.restore_order({9'000'000'000ULL, 1'010'000, 20, 0, 'S', {}}));
    assert(!engine.restore_order({UINT64_MAX, 1'020'000, 30, 0, 'B', {}}));
    require_valid(engine, 2, 2);
}

}  // namespace

int main() {
    test_checked_intrusive_queue_rejects_corruption();
    test_legacy_mutations_preserve_invariants();
    test_capacity_rejection_keeps_existing_state_consistent();
    test_snapshot_restore_accepts_opaque_ids();
    std::cout << "State consistency tests passed\n";
    return 0;
}
