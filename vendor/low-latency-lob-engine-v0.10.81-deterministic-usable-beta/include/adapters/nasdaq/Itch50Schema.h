#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lob::adapters::nasdaq::itch50 {

inline constexpr std::string_view specification_revision = "2023-04-28";
inline constexpr std::string_view specification_sha256 =
    "45e0531d1b4b3beb886e9618b2ab824a5aa9bda3a99c0dff03509306e68aacc3";

struct CommonHeader final {
    static constexpr std::size_t message_type_offset = 0;
    static constexpr std::size_t stock_locate_offset = 1;
    static constexpr std::size_t tracking_number_offset = 3;
    static constexpr std::size_t timestamp_offset = 5;
    static constexpr std::size_t timestamp_width = 6;
    static constexpr std::size_t size = 11;
};

enum class Category : std::uint8_t {
    System,
    Administrative,
    Order,
    Trade,
    Auction,
};

struct MessageDefinition final {
    char type;
    std::uint16_t length;
    Category category;
    std::string_view name;
};

// Exact inventory and wire lengths from the pinned TotalView-ITCH 5.0
// revision. Entries are ordered by the specification, not ASCII value.
inline constexpr std::array<MessageDefinition, 23> message_definitions{{
    {'S', 12, Category::System, "System Event"},
    {'R', 39, Category::Administrative, "Stock Directory"},
    {'H', 25, Category::Administrative, "Stock Trading Action"},
    {'Y', 20, Category::Administrative, "Reg SHO Restriction"},
    {'L', 26, Category::Administrative, "Market Participant Position"},
    {'V', 35, Category::Administrative, "MWCB Decline Levels"},
    {'W', 12, Category::Administrative, "MWCB Status"},
    {'K', 28, Category::Auction, "IPO Quoting Period Update"},
    {'J', 35, Category::Auction, "LULD Auction Collar"},
    {'h', 21, Category::Administrative, "Operational Halt"},
    {'A', 36, Category::Order, "Add Order"},
    {'F', 40, Category::Order, "Add Order with Attribution"},
    {'E', 31, Category::Order, "Order Executed"},
    {'C', 36, Category::Order, "Order Executed with Price"},
    {'X', 23, Category::Order, "Order Cancel"},
    {'D', 19, Category::Order, "Order Delete"},
    {'U', 35, Category::Order, "Order Replace"},
    {'P', 44, Category::Trade, "Trade"},
    {'Q', 40, Category::Trade, "Cross Trade"},
    {'B', 19, Category::Trade, "Broken Trade"},
    {'I', 50, Category::Auction, "Net Order Imbalance Indicator"},
    {'N', 20, Category::Administrative, "Retail Interest"},
    {'O', 48, Category::Auction, "Direct Listing Price Discovery"},
}};

[[nodiscard]] constexpr const MessageDefinition* find_message(
    char type) noexcept {
    for (const auto& definition : message_definitions) {
        if (definition.type == type) return &definition;
    }
    return nullptr;
}

[[nodiscard]] constexpr bool has_unique_types() noexcept {
    for (std::size_t left = 0; left < message_definitions.size(); ++left) {
        for (std::size_t right = left + 1;
             right < message_definitions.size(); ++right) {
            if (message_definitions[left].type == message_definitions[right].type) {
                return false;
            }
        }
    }
    return true;
}

static_assert(CommonHeader::size == 11);
static_assert(message_definitions.size() == 23);
static_assert(has_unique_types());

}  // namespace lob::adapters::nasdaq::itch50
