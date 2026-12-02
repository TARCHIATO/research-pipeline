#pragma once

#include <cstdint>
#include <string_view>

#include "sim/PacketEncoder.h"

namespace lob::sim::itch50 {

struct Header final {
    std::uint16_t stock_locate = 0;
    std::uint16_t tracking_number = 0;
    std::uint64_t timestamp = 0;
};

struct SystemEvent final {
    Header header{};
    char event_code = 'O';
};

struct StockDirectory final {
    Header header{};
    std::string_view stock;
    char market_category = 'Q';
    char financial_status = 'N';
    std::uint32_t round_lot_size = 100;
    char round_lots_only = 'N';
    char issue_classification = 'C';
    std::string_view issue_subtype = "  ";
    char authenticity = 'P';
    char short_sale_threshold = 'N';
    char ipo_flag = 'N';
    char luld_tier = '1';
    char etp_flag = 'N';
    std::uint32_t etp_leverage_factor = 1;
    char inverse_indicator = 'N';
};

struct TradingAction final {
    Header header{};
    std::string_view stock;
    char trading_state = 'T';
    std::string_view reason = "    ";
};

struct RegShoRestriction final {
    Header header{};
    std::string_view stock;
    char action = '0';
};

struct MarketParticipantPosition final {
    Header header{};
    std::string_view participant;
    std::string_view stock;
    char primary_market_maker = 'N';
    char market_maker_mode = 'N';
    char participant_state = 'A';
};

struct MwcbDeclineLevels final {
    Header header{};
    std::uint64_t level_one = 0;
    std::uint64_t level_two = 0;
    std::uint64_t level_three = 0;
};

struct MwcbStatus final {
    Header header{};
    char breached_level = '1';
};

struct IpoQuotingPeriod final {
    Header header{};
    std::string_view stock;
    std::uint32_t release_seconds = 1;
    char qualifier = 'A';
    std::uint32_t ipo_price = 1;
};

struct LuldAuctionCollar final {
    Header header{};
    std::string_view stock;
    std::uint32_t reference_price = 0;
    std::uint32_t upper_price = 0;
    std::uint32_t lower_price = 0;
    std::uint32_t extension_number = 0;
};

struct OperationalHalt final {
    Header header{};
    std::string_view stock;
    char market_code = 'Q';
    char action = 'H';
};

struct DirectListingPriceDiscovery final {
    Header header{};
    std::string_view stock;
    char open_eligible = 'N';
    std::uint32_t minimum_allowable_price = 0;
    std::uint32_t maximum_allowable_price = 0;
    std::uint32_t near_execution_price = 0;
    std::uint64_t near_execution_time = 0;
    std::uint32_t lower_price_range_collar = 0;
    std::uint32_t upper_price_range_collar = 0;
};

struct AddOrder final {
    Header header{};
    std::uint64_t order_reference = 0;
    char side = 'B';
    std::uint32_t shares = 0;
    std::string_view stock;
    std::uint32_t price = 0;
};

struct AddOrderWithAttribution final {
    AddOrder order{};
    std::string_view attribution;
};

struct OrderExecuted final {
    Header header{};
    std::uint64_t order_reference = 0;
    std::uint32_t executed_shares = 0;
    std::uint64_t match_number = 0;
};

struct OrderExecutedWithPrice final {
    OrderExecuted execution{};
    char printable = 'Y';
    std::uint32_t execution_price = 0;
};

struct OrderCancel final {
    Header header{};
    std::uint64_t order_reference = 0;
    std::uint32_t canceled_shares = 0;
};

struct OrderDelete final {
    Header header{};
    std::uint64_t order_reference = 0;
};

struct OrderReplace final {
    Header header{};
    std::uint64_t original_order_reference = 0;
    std::uint64_t new_order_reference = 0;
    std::uint32_t shares = 0;
    std::uint32_t price = 0;
};

struct NonCrossTrade final {
    Header header{};
    char side = 'B';
    std::uint32_t shares = 0;
    std::string_view stock;
    std::uint32_t price = 0;
    std::uint64_t match_number = 0;
};

struct CrossTrade final {
    Header header{};
    std::uint64_t shares = 0;
    std::string_view stock;
    std::uint32_t cross_price = 0;
    std::uint64_t match_number = 0;
    char cross_type = 'O';
};

struct BrokenTrade final {
    Header header{};
    std::uint64_t match_number = 0;
};

struct NetOrderImbalance final {
    Header header{};
    std::uint64_t paired_shares = 0;
    std::uint64_t imbalance_shares = 0;
    char imbalance_direction = 'N';
    std::string_view stock;
    std::uint32_t far_price = 0;
    std::uint32_t near_price = 0;
    std::uint32_t current_reference_price = 0;
    char cross_type = 'O';
    char price_variation_indicator = ' ';
};

struct RetailInterest final {
    Header header{};
    std::string_view stock;
    char interest_flag = 'N';
};

[[nodiscard]] EncodeResult encode(const SystemEvent& message);
[[nodiscard]] EncodeResult encode(const StockDirectory& message);
[[nodiscard]] EncodeResult encode(const TradingAction& message);
[[nodiscard]] EncodeResult encode(const RegShoRestriction& message);
[[nodiscard]] EncodeResult encode(const MarketParticipantPosition& message);
[[nodiscard]] EncodeResult encode(const MwcbDeclineLevels& message);
[[nodiscard]] EncodeResult encode(const MwcbStatus& message);
[[nodiscard]] EncodeResult encode(const IpoQuotingPeriod& message);
[[nodiscard]] EncodeResult encode(const LuldAuctionCollar& message);
[[nodiscard]] EncodeResult encode(const OperationalHalt& message);
[[nodiscard]] EncodeResult encode(const DirectListingPriceDiscovery& message);
[[nodiscard]] EncodeResult encode(const AddOrder& message);
[[nodiscard]] EncodeResult encode(const AddOrderWithAttribution& message);
[[nodiscard]] EncodeResult encode(const OrderExecuted& message);
[[nodiscard]] EncodeResult encode(const OrderExecutedWithPrice& message);
[[nodiscard]] EncodeResult encode(const OrderCancel& message);
[[nodiscard]] EncodeResult encode(const OrderDelete& message);
[[nodiscard]] EncodeResult encode(const OrderReplace& message);
[[nodiscard]] EncodeResult encode(const NonCrossTrade& message);
[[nodiscard]] EncodeResult encode(const CrossTrade& message);
[[nodiscard]] EncodeResult encode(const BrokenTrade& message);
[[nodiscard]] EncodeResult encode(const NetOrderImbalance& message);
[[nodiscard]] EncodeResult encode(const RetailInterest& message);

}  // namespace lob::sim::itch50
