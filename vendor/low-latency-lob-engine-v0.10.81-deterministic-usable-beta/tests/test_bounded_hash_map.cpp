#include <cassert>
#include <cstddef>
#include <iostream>

#include "utils/BoundedHashMap.h"

namespace {

struct CollidingHash {
    std::size_t operator()(int) const noexcept { return 7; }
};

using Map = lob::utils::BoundedHashMap<int, int, CollidingHash>;

void test_collision_update_capacity_and_backward_shift() {
    Map map(4);
    assert(map.capacity() == 4);
    assert(map.slot_count() == 8);
    assert(map.upsert(1, 10) == Map::UpsertResult::Inserted);
    assert(map.upsert(2, 20) == Map::UpsertResult::Inserted);
    assert(map.upsert(3, 30) == Map::UpsertResult::Inserted);
    assert(map.upsert(4, 40) == Map::UpsertResult::Inserted);
    assert(map.upsert(2, 200) == Map::UpsertResult::Updated);
    assert(*map.find(2) == 200);
    assert(map.upsert(5, 50) == Map::UpsertResult::Full);

    assert(map.remove(2));
    assert(map.find(1) && *map.find(1) == 10);
    assert(map.find(2) == nullptr);
    assert(map.find(3) && *map.find(3) == 30);
    assert(map.find(4) && *map.find(4) == 40);
    assert(map.upsert(5, 50) == Map::UpsertResult::Inserted);
    assert(!map.remove(99));

    int sum = 0;
    std::size_t count = 0;
    map.for_each([&](int, int value) { sum += value; ++count; });
    assert(count == 4);
    assert(sum == 130);
}

}  // namespace

int main() {
    test_collision_update_capacity_and_backward_shift();
    std::cout << "Bounded hash map tests passed\n";
    return 0;
}
