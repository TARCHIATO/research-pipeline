#ifndef ORDER_POOL_H
#define ORDER_POOL_H

#include <stdexcept>
#include "OrderStructures.h"
#include "utils/StableVector.h"
#include "core/MethodTrace.h"


// Fixed-size memory pool dedicated to order objects
//
// The pool provides deterministic O(1) allocation and deallocation by recycling pre-allocated Order objects through an intrusive free list
// The design avoids heap fragmentation and removes malloc/free latency from the matching engine critical path
class OrderPool {

public:

    explicit OrderPool(size_t capacity) {

        // Pre-allocate enough chunks to satisfy the initial capacity
        // Memory is reserved before market processing starts
        while (pool.size() < capacity) {
            allocate_new_chunk_and_link();
        }
    }

    // Allocate an Order object in constant time
    //
    // Normal execution does not trigger memory allocation
    // Dynamic expansion exists only as a safety fallback when capacity is exceeded
    Order* allocate() {
        METHOD_TRACE("OrderPool::allocate");

        if (!free_head) {

            // Emergency expansion path
            // Should not happen under normal production sizing
            allocate_new_chunk_and_link();
        }

        // Pop the first available object from the free list
        Order* o = free_head;
        free_head = o->next;

        // Reset intrusive links before returning ownership
        o->next = nullptr;
        o->prev = nullptr;

        return o;
    }

    // Return an object to the pool in constant time
    // The memory is recycled instead of released to the operating system.
    void deallocate(Order* o) {
        METHOD_TRACE("OrderPool::deallocate");

        o->next = free_head;
        free_head = o;
    }

    size_t total_capacity() const {
        return pool.size();
    }

    size_t memory_bytes() const {
        return pool.size() * sizeof(Order);
    }

private:

    // Chunk size chosen as a power of two to match StableVector optimization
    // Larger chunks reduce expansion frequency while maintaining predictable memory allocation behavior
    static constexpr std::size_t CHUNK_SIZE = 65536;



    // Allocate one physical memory chunk and attach it to the free list
    //
    // All objects inside the chunk are linked together once
    // Future allocations only perform pointer manipulation
    void allocate_new_chunk_and_link() {
        std::size_t start_idx = pool.size();

        // StableVector allocates a new chunk without moving existing objects
        pool.append_chunk();

        // Build the intrusive free list for the newly allocated block
        for (std::size_t i = start_idx;
            i < start_idx + CHUNK_SIZE - 1;
            ++i) {
            pool[i].next = &pool[i + 1];
        }

        // Connect the end of the new block to the existing free list
        pool[start_idx + CHUNK_SIZE - 1].next = free_head;

        // The first element of the new block becomes immediately available
        free_head = &pool[start_idx];
    }

private:

    // Stable chunk-based storage
    // Unlike std::vector, existing Order addresses remain valid when growing
    StableVector<Order, CHUNK_SIZE> pool;

    // Head of the recycled object list
    // Allocation and deallocation only modify this pointer
    Order* free_head = nullptr;
};

#endif
