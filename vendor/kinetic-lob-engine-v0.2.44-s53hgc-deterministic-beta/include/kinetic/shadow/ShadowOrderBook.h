#pragma once

#include "kinetic/contract/CanonicalRecord.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace kinetic::shadow {

enum class ApplyStatus : std::uint8_t {
    Applied = 0,
    Ignored = 1,
    Invalid = 2,
    UnknownOrder = 3,
    Capacity = 4,
    Unsupported = 5,
};

struct ApplyResult final {
    ApplyStatus status{ApplyStatus::Invalid};
    std::uint64_t order_id{};
    std::uint64_t quantity_before{};
    std::uint64_t quantity_after{};
};

struct OrderState final {
    std::uint64_t order_id{};
    std::int32_t price_ticks{};
    std::uint64_t quantity{};
    contract::Side side{contract::Side::Undefined};

    [[nodiscard]] bool operator==(const OrderState& other) const noexcept {
        return order_id == other.order_id && price_ticks == other.price_ticks &&
               quantity == other.quantity && side == other.side;
    }
};

template <std::size_t Capacity>
class ShadowOrderBook final {
    static_assert(Capacity > 0U);

public:
    [[nodiscard]] ApplyResult apply(
        const contract::CanonicalRecord& record) noexcept {
        if (!contract::validate(record)) {
            return {ApplyStatus::Invalid, record.order_id, 0U, 0U};
        }

        switch (record.event_type) {
            case contract::EventType::Add:
                return add(record);
            case contract::EventType::Cancel:
            case contract::EventType::Execute:
            case contract::EventType::Delete:
                return reduce(record);
            case contract::EventType::Replace:
                return {ApplyStatus::Unsupported, record.order_id, 0U, 0U};
            case contract::EventType::Invalid:
                return {ApplyStatus::Invalid, record.order_id, 0U, 0U};
        }
        return {ApplyStatus::Invalid, record.order_id, 0U, 0U};
    }

    [[nodiscard]] std::uint64_t quantity(std::uint64_t order_id) const noexcept {
        const std::size_t index = find(order_id);
        return index == Capacity ? 0U : quantities_[index];
    }

    [[nodiscard]] bool active(std::uint64_t order_id) const noexcept {
        return find(order_id) != Capacity;
    }

    [[nodiscard]] std::size_t activeCount() const noexcept { return active_count_; }

    [[nodiscard]] bool copyActive(const std::span<OrderState> output,
                                  std::size_t& written) const noexcept {
        if (output.size() < active_count_) {
            written = 0U;
            return false;
        }
        written = 0U;
        for (std::size_t index = 0U; index < Capacity; ++index) {
            if (active_[index]) {
                output[written++] =
                    OrderState{order_ids_[index], prices_[index], quantities_[index],
                               sides_[index]};
            }
        }
        return true;
    }

    void reset() noexcept {
        active_.fill(false);
        active_count_ = 0U;
    }

private:
    [[nodiscard]] ApplyResult add(
        const contract::CanonicalRecord& record) noexcept {
        if (record.side == contract::Side::Undefined || record.size_lots == 0U) {
            return {ApplyStatus::Invalid, record.order_id, 0U, 0U};
        }
        if (find(record.order_id) != Capacity) {
            return {ApplyStatus::Ignored, record.order_id,
                    quantity(record.order_id), quantity(record.order_id)};
        }
        const std::size_t index = freeSlot();
        if (index == Capacity) {
            return {ApplyStatus::Capacity, record.order_id, 0U, 0U};
        }
        order_ids_[index] = record.order_id;
        prices_[index] = record.price_ticks;
        quantities_[index] = record.size_lots;
        sides_[index] = record.side;
        active_[index] = true;
        ++active_count_;
        return {ApplyStatus::Applied, record.order_id, 0U, record.size_lots};
    }

    [[nodiscard]] ApplyResult reduce(
        const contract::CanonicalRecord& record) noexcept {
        const std::size_t index = find(record.order_id);
        if (index == Capacity) {
            return {ApplyStatus::UnknownOrder, record.order_id, 0U, 0U};
        }
        const std::uint64_t before = quantities_[index];
        const std::uint64_t amount = record.event_type == contract::EventType::Delete
                                          ? before
                                          : record.size_lots;
        if (amount == 0U) {
            return {ApplyStatus::Invalid, record.order_id, before, before};
        }
        const std::uint64_t after = amount >= before ? 0U : before - amount;
        quantities_[index] = after;
        if (after == 0U) {
            active_[index] = false;
            --active_count_;
        }
        return {ApplyStatus::Applied, record.order_id, before, after};
    }

    [[nodiscard]] std::size_t find(const std::uint64_t order_id) const noexcept {
        for (std::size_t index = 0U; index < Capacity; ++index) {
            if (active_[index] && order_ids_[index] == order_id) {
                return index;
            }
        }
        return Capacity;
    }

    [[nodiscard]] std::size_t freeSlot() const noexcept {
        for (std::size_t index = 0U; index < Capacity; ++index) {
            if (!active_[index]) {
                return index;
            }
        }
        return Capacity;
    }

    std::array<std::uint64_t, Capacity> order_ids_{};
    std::array<std::int32_t, Capacity> prices_{};
    std::array<std::uint64_t, Capacity> quantities_{};
    std::array<contract::Side, Capacity> sides_{};
    std::array<bool, Capacity> active_{};
    std::size_t active_count_{0U};
};

}  // namespace kinetic::shadow
