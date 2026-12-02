#ifndef NET_BOUNDED_MESSAGE_BUFFER_H
#define NET_BOUNDED_MESSAGE_BUFFER_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <type_traits>
#include <vector>

namespace net {

class BoundedMessageBuffer final {
public:
    struct Limits final {
        std::size_t max_messages = 4'096;
        std::size_t max_bytes = 1u * 1024u * 1024u;
    };

    enum class InsertResult : std::uint8_t {
        Inserted,
        Duplicate,
        ConflictingDuplicate,
        MessageCapacityExceeded,
        ByteCapacityExceeded,
        InvalidPayload,
    };

    struct DrainResult final {
        std::size_t messages = 0;
        std::size_t bytes = 0;
        bool delivery_rejected = false;
        bool sequence_exhausted = false;
    };

    explicit BoundedMessageBuffer(Limits limits)
        : entries_(limits.max_messages), arena_(limits.max_bytes) {}

    BoundedMessageBuffer(const BoundedMessageBuffer&) = delete;
    BoundedMessageBuffer& operator=(const BoundedMessageBuffer&) = delete;
    BoundedMessageBuffer(BoundedMessageBuffer&&) noexcept = default;
    BoundedMessageBuffer& operator=(BoundedMessageBuffer&&) noexcept = default;

    [[nodiscard]] InsertResult insert(std::uint64_t sequence,
                                      const std::uint8_t* data,
                                      std::uint16_t length,
                                      std::optional<std::uint64_t> metadata =
                                          std::nullopt) noexcept {
        if (length != 0 && data == nullptr) return InsertResult::InvalidPayload;
        for (const auto& entry : entries_) {
            if (!entry.active || entry.sequence != sequence) continue;
            if (entry.length != length ||
                (length != 0 &&
                 std::memcmp(arena_.data() + entry.offset, data, length) != 0)) {
                return InsertResult::ConflictingDuplicate;
            }
            return InsertResult::Duplicate;
        }
        if (message_count_ == entries_.size()) {
            return InsertResult::MessageCapacityExceeded;
        }
        if (static_cast<std::size_t>(length) > arena_.size() - byte_count_) {
            return InsertResult::ByteCapacityExceeded;
        }
        if (static_cast<std::size_t>(length) > arena_.size() - arena_used_) {
            compact();
        }
        if (static_cast<std::size_t>(length) > arena_.size() - arena_used_) {
            return InsertResult::ByteCapacityExceeded;
        }

        Entry* slot = nullptr;
        for (auto& entry : entries_) {
            if (!entry.active) {
                slot = &entry;
                break;
            }
        }
        if (slot == nullptr) return InsertResult::MessageCapacityExceeded;
        if (length != 0) {
            std::memcpy(arena_.data() + arena_used_, data, length);
        }
        *slot = {sequence, arena_used_, length,
                 metadata.value_or(0), metadata.has_value(), true};
        arena_used_ += length;
        byte_count_ += length;
        ++message_count_;
        return InsertResult::Inserted;
    }

    template <typename Handler>
    [[nodiscard]] DrainResult drain_contiguous(
        std::uint64_t& expected_sequence, Handler&& handler) {
        DrainResult result{};
        while (true) {
            Entry* entry = find_entry(expected_sequence);
            if (entry == nullptr) break;
            const std::uint8_t* data = entry->length == 0
                ? nullptr : arena_.data() + entry->offset;
            bool accepted = false;
            if constexpr (std::is_invocable_r_v<
                              bool, Handler&, std::uint64_t,
                              const std::uint8_t*, std::uint16_t,
                              std::optional<std::uint64_t>>) {
                accepted = handler(
                    entry->sequence, data, entry->length,
                    entry->has_metadata
                        ? std::optional<std::uint64_t>{entry->metadata}
                        : std::nullopt);
            } else {
                accepted = handler(entry->sequence, data, entry->length);
            }
            if (!accepted) {
                result.delivery_rejected = true;
                break;
            }
            const std::size_t length = entry->length;
            entry->active = false;
            --message_count_;
            byte_count_ -= length;
            ++result.messages;
            result.bytes += length;
            if (expected_sequence ==
                std::numeric_limits<std::uint64_t>::max()) {
                result.sequence_exhausted = true;
                break;
            }
            ++expected_sequence;
        }
        if (message_count_ == 0) {
            arena_used_ = 0;
        } else if (result.messages != 0) {
            compact();
        }
        return result;
    }

    [[nodiscard]] bool contains(std::uint64_t sequence) const noexcept {
        for (const auto& entry : entries_) {
            if (entry.active && entry.sequence == sequence) return true;
        }
        return false;
    }

    [[nodiscard]] std::optional<std::uint64_t> lowest_sequence() const noexcept {
        std::optional<std::uint64_t> lowest;
        for (const auto& entry : entries_) {
            if (entry.active && (!lowest || entry.sequence < *lowest)) {
                lowest = entry.sequence;
            }
        }
        return lowest;
    }

    void clear() noexcept {
        for (auto& entry : entries_) entry.active = false;
        message_count_ = 0;
        byte_count_ = 0;
        arena_used_ = 0;
    }

    [[nodiscard]] std::size_t size() const noexcept { return message_count_; }
    [[nodiscard]] std::size_t bytes() const noexcept { return byte_count_; }
    [[nodiscard]] std::size_t message_capacity() const noexcept {
        return entries_.size();
    }
    [[nodiscard]] std::size_t byte_capacity() const noexcept {
        return arena_.size();
    }
    [[nodiscard]] std::size_t memory_footprint_bytes() const noexcept {
        return entries_.capacity() * sizeof(Entry) + arena_.capacity();
    }

private:
    struct Entry final {
        std::uint64_t sequence = 0;
        std::size_t offset = 0;
        std::uint16_t length = 0;
        std::uint64_t metadata = 0;
        bool has_metadata = false;
        bool active = false;
    };

    [[nodiscard]] Entry* find_entry(std::uint64_t sequence) noexcept {
        for (auto& entry : entries_) {
            if (entry.active && entry.sequence == sequence) return &entry;
        }
        return nullptr;
    }

    void compact() noexcept {
        std::size_t destination = 0;
        for (auto& entry : entries_) {
            if (!entry.active) continue;
            if (entry.length != 0 && entry.offset != destination) {
                std::memmove(arena_.data() + destination,
                             arena_.data() + entry.offset, entry.length);
            }
            entry.offset = destination;
            destination += entry.length;
        }
        arena_used_ = destination;
    }

    std::vector<Entry> entries_;
    std::vector<std::uint8_t> arena_;
    std::size_t message_count_ = 0;
    std::size_t byte_count_ = 0;
    std::size_t arena_used_ = 0;
};

}  // namespace net

#endif
