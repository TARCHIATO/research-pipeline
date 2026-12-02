#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <limits>

#include "core/OrderStructures.h"

namespace {

uint64_t mix(uint64_t value) {
    value ^= value >> 30;
    value *= UINT64_C(0xbf58476d1ce4e5b9);
    value ^= value >> 27;
    value *= UINT64_C(0x94d049bb133111eb);
    return value ^ (value >> 31);
}

void test_full_width_ids_and_capacity() {
    OrderMap map(3);
    std::array<Order, 4> orders{};
    constexpr std::array<uint64_t, 4> ids{
        0, 9'000'000'000ULL, std::numeric_limits<uint64_t>::max(),
        UINT64_C(0xfedcba9876543210)};

    assert(map.capacity() == 3);
    assert(map.slot_count() == 8);
    assert(map.size() == 0);
    assert(map.add(ids[0], &orders[0]));
    assert(map.add(ids[1], &orders[1]));
    assert(map.add(ids[2], &orders[2]));
    assert(map.full());
    assert(!map.add(ids[3], &orders[3]));
    assert(map.find(ids[0]) == &orders[0]);
    assert(map.find(ids[1]) == &orders[1]);
    assert(map.find(ids[2]) == &orders[2]);
    assert(map.find(ids[3]) == nullptr);
}

void test_duplicate_is_non_destructive() {
    OrderMap map(2);
    Order original{};
    Order replacement{};
    constexpr uint64_t id = UINT64_C(0x8000000000000001);

    assert(map.add(id, &original));
    assert(!map.add(id, &replacement));
    assert(map.size() == 1);
    assert(map.find(id) == &original);
    assert(!map.add(7, nullptr));
}

void test_backward_shift_preserves_collision_cluster() {
    OrderMap map(4);
    std::array<Order, 5> orders{};
    std::array<uint64_t, 5> colliding{};
    std::size_t count = 0;

    // Deliberately build one wrapped linear-probing cluster. The production
    // mixer is repeated here so this remains a deterministic adversarial test.
    for (uint64_t candidate = 0; count < colliding.size(); ++candidate) {
        if ((mix(candidate) & (map.slot_count() - 1)) == 7) {
            colliding[count++] = candidate;
        }
    }

    for (std::size_t i = 0; i < 4; ++i) {
        assert(map.add(colliding[i], &orders[i]));
    }
    assert(map.remove(colliding[1]));
    assert(map.find(colliding[0]) == &orders[0]);
    assert(map.find(colliding[1]) == nullptr);
    assert(map.find(colliding[2]) == &orders[2]);
    assert(map.find(colliding[3]) == &orders[3]);

    assert(map.add(colliding[4], &orders[4]));
    assert(map.find(colliding[4]) == &orders[4]);
    assert(!map.remove(UINT64_C(0xaaaaaaaaaaaaaaaa)));
    assert(map.size() == 4);
}

void test_iteration_visits_only_active_orders() {
    OrderMap map(4);
    std::array<Order, 3> orders{};
    orders[0].order_id = 10;
    orders[1].order_id = 20;
    orders[2].order_id = 30;
    assert(map.add(10, &orders[0]));
    assert(map.add(20, &orders[1]));
    assert(map.add(30, &orders[2]));
    assert(map.remove(20));

    uint64_t sum = 0;
    std::size_t visits = 0;
    map.for_each_active([&](const Order& order) {
        sum += order.order_id;
        ++visits;
    });
    assert(visits == 2);
    assert(sum == 40);
}

}  // namespace

int main() {
    test_full_width_ids_and_capacity();
    test_duplicate_is_non_destructive();
    test_backward_shift_preserves_collision_cluster();
    test_iteration_visits_only_active_orders();
    std::cout << "Opaque order map tests passed\n";
    return 0;
}
