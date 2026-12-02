#pragma once
#include "research/units.hpp"
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace research {
// Session-lifetime retention: no tombstone eviction can silently admit a
// duplicate. Capacity exhaustion is an explicit stop, never an allocation.
template <class T, std::size_t Capacity> class FixedTable final {
    static_assert(std::has_single_bit(Capacity));
    struct Slot {
        std::uint64_t key{};
        T value{};
    };
    std::array<Slot, Capacity> slots_{};
    std::size_t size_{};

  public:
    [[nodiscard]] T* find(std::uint64_t key) noexcept {
        if (key == 0)
            return nullptr;
        const auto start =
            static_cast<std::size_t>(key * UINT64_C(11400714819323198485)) & (Capacity - 1);
        for (std::size_t n = 0; n < Capacity; ++n) {
            auto& slot = slots_[(start + n) & (Capacity - 1)];
            if (slot.key == key)
                return &slot.value;
            if (slot.key == 0)
                return nullptr;
        }
        return nullptr;
    }
    [[nodiscard]] const T* find(std::uint64_t key) const noexcept {
        return const_cast<FixedTable*>(this)->find(key);
    }
    [[nodiscard]] bool has_room() const noexcept {
        return size_ < Capacity;
    }
    [[nodiscard]] bool insert(std::uint64_t key, const T& value) noexcept {
        if (key == 0 || !has_room() || find(key) != nullptr)
            return false;
        const auto start =
            static_cast<std::size_t>(key * UINT64_C(11400714819323198485)) & (Capacity - 1);
        for (std::size_t n = 0; n < Capacity; ++n) {
            auto& slot = slots_[(start + n) & (Capacity - 1)];
            if (slot.key == 0) {
                slot = {key, value};
                ++size_;
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] std::size_t size() const noexcept {
        return size_;
    }
    template <class Function> void for_each(Function&& f) const noexcept {
        for (const auto& slot : slots_)
            if (slot.key != 0)
                f(slot.key, slot.value);
    }
};

} // namespace research
