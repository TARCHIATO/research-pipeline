#pragma once

#include "kinetic/contract/CanonicalRecord.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace kinetic::replay {

enum class ReferenceApplyStatus : std::uint8_t {
    Applied = 0,
    Ignored = 1,
    Invalid = 2,
    UnknownOrder = 3,
    Capacity = 4,
    Unsupported = 5,
};

struct ReferenceApplyResult final {
    ReferenceApplyStatus status{ReferenceApplyStatus::Invalid};
    std::uint64_t order_id{};
    std::uint64_t quantity_before{};
    std::uint64_t quantity_after{};
};

// Independent, fixed-capacity model used only as a differential oracle. It
// intentionally does not share implementation code with ShadowOrderBook.
template <std::size_t Capacity>
class ReferenceOrderBook final {
    static_assert(Capacity > 0U);

public:
    [[nodiscard]] ReferenceApplyResult apply(
        const contract::CanonicalRecord& record) noexcept {
        if (!contract::validate(record)) {
            return {ReferenceApplyStatus::Invalid, record.order_id, 0U, 0U};
        }
        switch (record.event_type) {
            case contract::EventType::Add:
                return add(record);
            case contract::EventType::Cancel:
            case contract::EventType::Execute:
            case contract::EventType::Delete:
                return reduce(record);
            case contract::EventType::Replace:
                return {ReferenceApplyStatus::Unsupported, record.order_id, 0U, 0U};
            case contract::EventType::Invalid:
                return {ReferenceApplyStatus::Invalid, record.order_id, 0U, 0U};
        }
        return {ReferenceApplyStatus::Invalid, record.order_id, 0U, 0U};
    }

    [[nodiscard]] std::uint64_t quantity(
        const std::uint64_t order_id) const noexcept {
        const std::size_t index = lookup(order_id);
        return index == Capacity ? 0U : entries_[index].quantity;
    }

    [[nodiscard]] bool active(const std::uint64_t order_id) const noexcept {
        return lookup(order_id) != Capacity;
    }

    [[nodiscard]] std::size_t activeCount() const noexcept {
        return active_count_;
    }

    void reset() noexcept {
        for (Entry& entry : entries_) {
            entry = Entry{};
        }
        active_count_ = 0U;
    }

private:
    struct Entry final {
        std::uint64_t order_id{};
        std::uint64_t quantity{};
        bool active{false};
    };

    [[nodiscard]] ReferenceApplyResult add(
        const contract::CanonicalRecord& record) noexcept {
        if (record.side == contract::Side::Undefined || record.size_lots == 0U) {
            return {ReferenceApplyStatus::Invalid, record.order_id, 0U, 0U};
        }
        const std::size_t existing = lookup(record.order_id);
        if (existing != Capacity) {
            return {ReferenceApplyStatus::Ignored, record.order_id,
                    entries_[existing].quantity, entries_[existing].quantity};
        }
        const std::size_t free = firstFree();
        if (free == Capacity) {
            return {ReferenceApplyStatus::Capacity, record.order_id, 0U, 0U};
        }
        entries_[free] = Entry{record.order_id, record.size_lots, true};
        ++active_count_;
        return {ReferenceApplyStatus::Applied, record.order_id, 0U,
                record.size_lots};
    }

    [[nodiscard]] ReferenceApplyResult reduce(
        const contract::CanonicalRecord& record) noexcept {
        const std::size_t index = lookup(record.order_id);
        if (index == Capacity) {
            return {ReferenceApplyStatus::UnknownOrder, record.order_id, 0U, 0U};
        }
        const std::uint64_t before = entries_[index].quantity;
        const std::uint64_t amount =
            record.event_type == contract::EventType::Delete ? before
                                                              : record.size_lots;
        if (amount == 0U) {
            return {ReferenceApplyStatus::Invalid, record.order_id, before, before};
        }
        const std::uint64_t after = amount >= before ? 0U : before - amount;
        entries_[index].quantity = after;
        if (after == 0U) {
            entries_[index].active = false;
            --active_count_;
        }
        return {ReferenceApplyStatus::Applied, record.order_id, before, after};
    }

    [[nodiscard]] std::size_t lookup(
        const std::uint64_t order_id) const noexcept {
        for (std::size_t index = 0U; index < Capacity; ++index) {
            if (entries_[index].active && entries_[index].order_id == order_id) {
                return index;
            }
        }
        return Capacity;
    }

    [[nodiscard]] std::size_t firstFree() const noexcept {
        for (std::size_t index = 0U; index < Capacity; ++index) {
            if (!entries_[index].active) {
                return index;
            }
        }
        return Capacity;
    }

    std::array<Entry, Capacity> entries_{};
    std::size_t active_count_{0U};
};

}  // namespace kinetic::replay
