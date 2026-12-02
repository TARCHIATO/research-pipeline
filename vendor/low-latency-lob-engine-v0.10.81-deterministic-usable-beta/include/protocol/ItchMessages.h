#ifndef ITCH_MESSAGES_H
#define ITCH_MESSAGES_H

#include <cstdint>

// Disable compiler-inserted padding to ensure the structure layout matches the exact binary representation defined by the ITCH protocol
#pragma pack(push, 1)

// Message Type 'A' - Add Order
struct AddOrderMsg {
    char     msg_type;           // Message identifier ('A' for Add Order)
    uint32_t stock_locate;       // Instrument identifier assigned by the exchange
    uint16_t tracking_number;    // Exchange-generated tracking sequence number
    uint64_t timestamp;          // Nanosecond timestamp since midnight
    uint64_t order_id;           // Unique identifier assigned to the order
    char     buy_sell_indicator; // Order side indicator ('B' for Buy, 'S' for Sell)
    uint32_t shares;             // Number of shares associated with the order
    char     stock[8];           // Fixed-width stock symbol field
    uint32_t price;              // Price represented with 4 implicit decimal places
};

// Type 'F' - Add Order with MPID (Attribution)
struct AddOrderMPIDMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    uint64_t order_id;
    char     buy_sell_indicator;
    uint32_t shares;
    char     stock[8];
    uint32_t price;
    char     attribution[4]; // Market Maker ID
};

// Type 'E' - Order Executed
struct OrderExecutedMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    uint64_t order_id;
    uint32_t executed_shares;
    uint64_t match_number;
};

// Type 'X' - Order Cancel (Partial reduction)
struct OrderCancelMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    uint64_t order_id;
    uint32_t canceled_shares;
};

// Type 'D' - Order Delete (Total removal)
struct OrderDeleteMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    uint64_t order_id;
};

// Type 'U' - Order Replace (Modifying price/size changes ID)
struct OrderReplaceMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    uint64_t original_order_id;
    uint64_t new_order_id;
    uint32_t shares;
    uint32_t price;
};

// NOTE on wire-format fidelity: the real Nasdaq TotalView-ITCH 5.0 spec uses
// a 2-byte stock_locate and a 6-byte timestamp, not the 4-byte/8-byte fields
// used throughout this codebase. That deviation predates this change and is
// preserved here for internal consistency (all structs, old and new, agree
// with each other) rather than silently "fixed" in only the new messages,
// which would make old and new structs mutually incompatible. Decoding a
// genuine Nasdaq capture byte-for-byte requires narrowing these two fields
// project-wide - tracked as a follow-up, not done in this change.

// Type 'R' - Stock Directory
// Sent once per instrument at the start of a trading session, before any
// order/trade message referencing that instrument. Establishes the
// stock_locate -> ticker mapping and basic tradability rules. See
// protocol/StockDirectory.h for the registry that consumes this message.
struct StockDirectoryMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    char     stock[8];
    char     market_category;
    char     financial_status_indicator;
    uint32_t round_lot_size;
    char     round_lots_only;      // 'Y' / 'N'
    char     issue_classification;
    char     trading_state;        // 'H' halted / 'T' trading / 'P' paused / 'Q' quotation-only
};

// Type 'H' - Trading Action (halts, resumes, pauses, LULD state changes)
struct TradingActionMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    char     stock[8];
    char     trading_state;  // 'H' halted / 'T' trading / 'P' paused / 'Q' quotation-only
    char     reserved;
    char     reason[4];      // exchange-defined halt reason code
};

// Type 'P' - Trade (non-cross)
// Reports a hidden/non-displayed order that executed and printed to the
// tape. Does not affect the resting (displayed) book.
struct TradeMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    uint64_t order_id;
    char     buy_sell_indicator;
    uint32_t shares;
    char     stock[8];
    uint32_t price;
    uint64_t match_number;
};

// Type 'Q' - Cross Trade
// Reports the result of an auction (opening/closing/halt/IPO cross).
struct CrossTradeMsg {
    char     msg_type;
    uint32_t stock_locate;
    uint16_t tracking_number;
    uint64_t timestamp;
    uint64_t shares;
    char     stock[8];
    uint32_t cross_price;
    uint64_t match_number;
    char     cross_type; // 'O' opening / 'C' closing / 'H' halt / 'I' intraday
};

#pragma pack(pop)

#endif