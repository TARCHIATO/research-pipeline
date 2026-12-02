#ifndef ORDER_STRUCTURES_H
#define ORDER_STRUCTURES_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

// Intrusive order representation shared across the matching engine
// Orders are owned and mutated by one book thread; cache-line alignment would not prevent cross-thread false sharing here and would inflate every order from roughly 40 bytes to 64 bytes
struct Order {
    uint64_t order_id;
    uint32_t price;
    uint32_t shares;
    uint16_t stock_id;  // Dense integer ID for O(1) array access in LobEngine
    char     side;      // 'B' (Bid) or 'S' (Ask)
    // Fixed-width attribution; all-zero means unattributed.
    std::array<char, 8> participant{};
    // Intrusive doubly linked list pointers
    Order* next = nullptr;
    Order* prev = nullptr;
};

static_assert(sizeof(Order) == 48,
              "Order unexpectedly grew; review the hot-path memory layout");

// FIFO queue preserving time priority within a single price level
class OrderQueue {
public:
    // Append a new order while preserving FIFO ordering
    void push_back(Order* o) {
        o->next = nullptr;
        o->prev = tail;

        if (tail) tail->next = o;
        tail = o;

        // Initialize the queue if this is the first order
        if (!head) head = o;
    }

    // Remove an order from any position in constant time
    void remove(Order* o) {
        // Reconnect the previous element to the next one
        if (o->prev) o->prev->next = o->next;
        else head = o->next;

        // Reconnect the next element to the previous one
        if (o->next) o->next->prev = o->prev;
        else tail = o->prev;

        // Detach the node before returning it to the memory pool
        o->next = nullptr;
        o->prev = nullptr;
    }

    bool empty() const { return head == nullptr; }
    Order* get_head() const { return head; }

    // Offline structural inspection. The explicit bound guarantees termination
    // even if corrupted intrusive links contain a cycle.
    template <typename Function>
    bool for_each_checked(std::size_t maximum_orders, Function&& function) const {
        if ((head == nullptr) != (tail == nullptr)) return false;

        const Order* previous = nullptr;
        const Order* current = head;
        std::size_t visited = 0;
        while (current != nullptr) {
            if (visited++ == maximum_orders || current->prev != previous) return false;
            function(*current);
            previous = current;
            current = current->next;
        }
        return previous == tail && (tail == nullptr || tail->next == nullptr);
    }

private:
    Order* head = nullptr;
    Order* tail = nullptr;
};

// Fixed-capacity lookup for opaque venue order identifiers. Storage is fully
// allocated at construction and never grows, rehashes, or allocates on the hot
// path. A maximum 50% load factor keeps unsuccessful probes bounded in normal
// operation. Backward-shift deletion avoids tombstones and their unbounded
// accumulation during long sessions.
class OrderMap {
public:
    explicit OrderMap(std::size_t active_order_capacity = 1u << 20)
        : max_size_(active_order_capacity), slots_(slot_count_for(active_order_capacity)) {
        if (active_order_capacity == 0) {
            throw std::invalid_argument("OrderMap capacity must be positive");
        }
    }

    // Returns false for a duplicate key, null value, or exhausted capacity.
    // No existing entry is modified on failure.
    [[nodiscard]] bool add(uint64_t id, Order* order) noexcept {
        if (order == nullptr || size_ == max_size_) return false;

        std::size_t index = bucket(id);
        for (std::size_t probe = 0; probe < slots_.size(); ++probe) {
            Slot& slot = slots_[index];
            if (slot.order == nullptr) {
                slot.id = id;
                slot.order = order;
                ++size_;
                return true;
            }
            if (slot.id == id) return false;
            index = next(index);
        }
        return false;
    }

    Order* find(uint64_t id) noexcept {
        return const_cast<Order*>(static_cast<const OrderMap&>(*this).find(id));
    }

    const Order* find(uint64_t id) const noexcept {
        std::size_t index = bucket(id);
        for (std::size_t probe = 0; probe < slots_.size(); ++probe) {
            const Slot& slot = slots_[index];
            if (slot.order == nullptr) return nullptr;
            if (slot.id == id) return slot.order;
            index = next(index);
        }
        return nullptr;
    }

    template <typename Function>
    void for_each_active(Function&& function) const {
        for (const Slot& slot : slots_) {
            if (slot.order != nullptr) function(*slot.order);
        }
    }

    [[nodiscard]] bool remove(uint64_t id) noexcept {
        std::size_t hole = bucket(id);
        for (std::size_t probe = 0; probe < slots_.size(); ++probe) {
            if (slots_[hole].order == nullptr) return false;
            if (slots_[hole].id == id) break;
            hole = next(hole);
        }
        if (slots_[hole].order == nullptr || slots_[hole].id != id) return false;

        // Move entries whose probe sequence crosses the hole one slot cluster
        // at a time. This preserves lookup reachability without tombstones.
        std::size_t scan = next(hole);
        while (slots_[scan].order != nullptr) {
            const std::size_t home = bucket(slots_[scan].id);
            if (probe_distance(home, hole) < probe_distance(home, scan)) {
                slots_[hole] = slots_[scan];
                hole = scan;
            }
            scan = next(scan);
        }
        slots_[hole] = Slot{};
        --size_;
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return max_size_; }
    [[nodiscard]] bool full() const noexcept { return size_ == max_size_; }
    [[nodiscard]] std::size_t slot_count() const noexcept { return slots_.size(); }
    [[nodiscard]] std::size_t memory_bytes() const noexcept {
        return slots_.capacity() * sizeof(Slot);
    }

private:
    struct Slot {
        uint64_t id = 0;
        Order* order = nullptr;
    };

    static std::size_t slot_count_for(std::size_t max_size) {
        constexpr std::size_t highest_power_of_two =
            std::size_t{1} << (std::numeric_limits<std::size_t>::digits - 1);
        if (max_size == 0 || max_size > highest_power_of_two / 2) {
            throw std::length_error("OrderMap capacity is too large");
        }

        const std::size_t required = std::max<std::size_t>(2, max_size * 2);
        std::size_t count = 1;
        while (count < required) count <<= 1;
        return count;
    }

    static uint64_t mix(uint64_t value) noexcept {
        value ^= value >> 30;
        value *= UINT64_C(0xbf58476d1ce4e5b9);
        value ^= value >> 27;
        value *= UINT64_C(0x94d049bb133111eb);
        return value ^ (value >> 31);
    }

    [[nodiscard]] std::size_t bucket(uint64_t id) const noexcept {
        return static_cast<std::size_t>(mix(id)) & (slots_.size() - 1);
    }

    [[nodiscard]] std::size_t next(std::size_t index) const noexcept {
        return (index + 1) & (slots_.size() - 1);
    }

    [[nodiscard]] std::size_t probe_distance(std::size_t home,
                                             std::size_t position) const noexcept {
        return (position - home) & (slots_.size() - 1);
    }

    std::size_t max_size_;
    std::vector<Slot> slots_;
    std::size_t size_ = 0;
};

#endif
