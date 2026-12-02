#ifndef CORE_BOOK_EVENT_H
#define CORE_BOOK_EVENT_H

#include <cstdint>

// Fixed binary event representation shared by mmap persistence and UDP publication.
// Layout changes require protocol versioning due to external consumer compatibility.
//
// Design choices:
//  - Flat layout avoids tagged-union decoding overhead in latency-sensitive paths.
//  - 64-byte size guarantees cache-line alignment and predictable record boundaries.
//  - 64-bit shares supports exchange messages with larger quantity fields.
enum class BookEventType : uint8_t {
    ADD           = 1, // New resting order
    EXECUTE       = 2, // Execution against an existing order
    CANCEL        = 3, // Partial order quantity reduction
    DELETE        = 4, // Full order removal
    REPLACE       = 5, // Replace existing order with updated parameters
    TRADE         = 6, // Non-displayed trade print
    CROSS_TRADE   = 7, // Auction or cross execution print
    TRADING_STATE = 8, // Instrument trading status update
};

#pragma pack(push, 1)
struct alignas(64) BookEvent {
    uint64_t seq_no;             // Assigned by BookPublisher during archival
    uint64_t exchange_timestamp; // Exchange event timestamp from ITCH
    uint64_t order_id;           // Primary order identifier
    uint64_t order_id2;          // Secondary identifier or match number
    uint64_t shares;
    uint32_t price;              // Fixed-point price representation
    uint16_t stock_id;            // Internal dense instrument identifier
    BookEventType type;
    char     side;                // Order side or cross execution type
    char     trading_state;       // Instrument state for status events
    char     stock[8];            // Fixed-width ticker symbol
    char     _reserved[7];        // Reserved space for future extensions
};
#pragma pack(pop)

static_assert(sizeof(BookEvent) == 64, "BookEvent must stay exactly one cache line / a clean UDP+mmap record size");
static_assert(alignof(BookEvent) == 64, "BookEvent must stay cache-line aligned");

#endif