#ifndef UTILS_BOUNDED_HASH_MAP_H
#define UTILS_BOUNDED_HASH_MAP_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace lob::utils {

template <typename Key, typename Value, typename Hash = std::hash<Key>>
class BoundedHashMap final {
public:
    enum class InsertResult : std::uint8_t { Inserted, Duplicate, Full };
    enum class UpsertResult : std::uint8_t { Inserted, Updated, Full };

    explicit BoundedHashMap(std::size_t maximum_size, Hash hash = {})
        : maximum_size_(maximum_size), slots_(slot_count_for(maximum_size)),
          hash_(std::move(hash)) {
        if (maximum_size == 0) {
            throw std::invalid_argument("BoundedHashMap capacity must be positive");
        }
    }

    [[nodiscard]] UpsertResult upsert(const Key& key, const Value& value) noexcept {
        std::size_t index = bucket(key);
        for (std::size_t probe = 0; probe < slots_.size(); ++probe) {
            Slot& slot = slots_[index];
            if (!slot.occupied) {
                if (size_ == maximum_size_) return UpsertResult::Full;
                slot.key = key;
                slot.value = value;
                slot.occupied = true;
                ++size_;
                return UpsertResult::Inserted;
            }
            if (slot.key == key) {
                slot.value = value;
                return UpsertResult::Updated;
            }
            index = next(index);
        }
        return UpsertResult::Full;
    }

    [[nodiscard]] InsertResult insert(const Key& key, const Value& value) noexcept {
        std::size_t index = bucket(key);
        for (std::size_t probe = 0; probe < slots_.size(); ++probe) {
            Slot& slot = slots_[index];
            if (!slot.occupied) {
                if (size_ == maximum_size_) return InsertResult::Full;
                slot.key = key;
                slot.value = value;
                slot.occupied = true;
                ++size_;
                return InsertResult::Inserted;
            }
            if (slot.key == key) return InsertResult::Duplicate;
            index = next(index);
        }
        return InsertResult::Full;
    }

    [[nodiscard]] Value* find(const Key& key) noexcept {
        return const_cast<Value*>(static_cast<const BoundedHashMap&>(*this).find(key));
    }

    [[nodiscard]] const Value* find(const Key& key) const noexcept {
        std::size_t index = bucket(key);
        for (std::size_t probe = 0; probe < slots_.size(); ++probe) {
            const Slot& slot = slots_[index];
            if (!slot.occupied) return nullptr;
            if (slot.key == key) return &slot.value;
            index = next(index);
        }
        return nullptr;
    }

    [[nodiscard]] bool remove(const Key& key) noexcept {
        std::size_t hole = bucket(key);
        for (std::size_t probe = 0; probe < slots_.size(); ++probe) {
            if (!slots_[hole].occupied) return false;
            if (slots_[hole].key == key) break;
            hole = next(hole);
        }
        if (!slots_[hole].occupied || !(slots_[hole].key == key)) return false;

        std::size_t scan = next(hole);
        while (slots_[scan].occupied) {
            const std::size_t home = bucket(slots_[scan].key);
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

    template <typename Function>
    void for_each(Function&& function) const {
        for (const Slot& slot : slots_) {
            if (slot.occupied) function(slot.key, slot.value);
        }
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return maximum_size_; }
    [[nodiscard]] std::size_t slot_count() const noexcept { return slots_.size(); }
    [[nodiscard]] bool full() const noexcept { return size_ == maximum_size_; }
    [[nodiscard]] std::size_t memory_bytes() const noexcept {
        return slots_.capacity() * sizeof(Slot);
    }

private:
    struct Slot {
        Key key{};
        Value value{};
        bool occupied = false;
    };

    static std::size_t slot_count_for(std::size_t maximum_size) {
        constexpr std::size_t highest_power_of_two =
            std::size_t{1} << (std::numeric_limits<std::size_t>::digits - 1);
        if (maximum_size == 0 || maximum_size > highest_power_of_two / 2) {
            throw std::length_error("BoundedHashMap capacity is too large");
        }
        const std::size_t required = std::max<std::size_t>(2, maximum_size * 2);
        std::size_t count = 1;
        while (count < required) count <<= 1;
        return count;
    }

    static std::uint64_t mix(std::uint64_t value) noexcept {
        value ^= value >> 30;
        value *= UINT64_C(0xbf58476d1ce4e5b9);
        value ^= value >> 27;
        value *= UINT64_C(0x94d049bb133111eb);
        return value ^ (value >> 31);
    }

    [[nodiscard]] std::size_t bucket(const Key& key) const noexcept {
        return static_cast<std::size_t>(mix(static_cast<std::uint64_t>(hash_(key)))) &
               (slots_.size() - 1);
    }

    [[nodiscard]] std::size_t next(std::size_t index) const noexcept {
        return (index + 1) & (slots_.size() - 1);
    }

    [[nodiscard]] std::size_t probe_distance(std::size_t home,
                                             std::size_t position) const noexcept {
        return (position - home) & (slots_.size() - 1);
    }

    std::size_t maximum_size_;
    std::vector<Slot> slots_;
    std::size_t size_ = 0;
    Hash hash_;
};

}  // namespace lob::utils

#endif
