#ifndef PROTOCOL_STOCK_DIRECTORY_H
#define PROTOCOL_STOCK_DIRECTORY_H

#include <cstdint>
#include <cstring>
#include <array>

// Per-instrument metadata registry, populated by the ITCH Stock Directory
// ('R') message and kept current by Trading Action ('H') messages.
//
// Previously the decoder read stock_locate off every message and simply
// never looked at it - the ticker embedded directly in each Add Order
// message was enough to drive the book. That still works for book
// mechanics, but it means nothing ever validates that stock_locate refers
// to an instrument the exchange actually announced, and nothing tracks
// round lot size or halt/pause state at all. This registry closes both
// gaps.
namespace protocol {

struct InstrumentInfo {
    char     ticker[8] = { ' ',' ',' ',' ',' ',' ',' ',' ' };
    uint32_t round_lot_size = 0;
    char     trading_state = 0; // 0 = "no Trading Action/Directory seen yet"; see is_halted()
    bool     known = false;     // true once a Stock Directory message has registered this locate
    uint32_t internal_instrument_id = 0;
};

// Flat, fixed-capacity table indexed directly by stock_locate.
//
// stock_locate is assigned by the exchange as a small dense integer for the
// duration of a trading session (Nasdaq typically keeps it well under
// 16 000 even on the busiest days), so direct array indexing - exactly the
// same trick OrderMap and LobEngine's ticker_cache already use - gives O(1)
// lookup with zero hashing and no pointer chasing, at the cost of a fixed
// ~1.5MB table allocated once at startup instead of growing dynamically.
class StockDirectory {
public:
    static constexpr uint32_t MAX_STOCK_LOCATE = 65536;

    StockDirectory() = default;
    StockDirectory(const StockDirectory&) = delete;
    StockDirectory& operator=(const StockDirectory&) = delete;

    // Called on 'R' Stock Directory messages.
    const InstrumentInfo* register_instrument(uint32_t stock_locate, const char* ticker_8,
                                              uint32_t round_lot_size, char trading_state) {
        if (stock_locate >= MAX_STOCK_LOCATE) [[unlikely]] {
            ++out_of_range_count_;
            return nullptr;
        }
        InstrumentInfo& info = table_[stock_locate];
        if (!info.known) {
            info.internal_instrument_id = next_internal_instrument_id_++;
            ++known_instrument_count_;
        }
        std::memcpy(info.ticker, ticker_8, 8);
        info.round_lot_size = round_lot_size;
        info.trading_state = trading_state;
        info.known = true;
        return &info;
    }

    // Called on 'H' Trading Action messages - updates halt/pause/resume
    // state only, without requiring a full re-announcement of the
    // instrument's static metadata.
    void update_trading_state(uint32_t stock_locate, char trading_state) {
        if (stock_locate >= MAX_STOCK_LOCATE) [[unlikely]] {
            ++out_of_range_count_;
            return;
        }
        InstrumentInfo& info = table_[stock_locate];
        if (!info.known) {
            info.internal_instrument_id = next_internal_instrument_id_++;
            ++known_instrument_count_;
        }
        info.trading_state = trading_state;
        info.known = true;
    }

    // Returns nullptr if this stock_locate has never been announced via a
    // Stock Directory message. Callers use this to flag order/trade
    // messages referencing an instrument the feed never introduced - either
    // a genuine upstream protocol violation, or evidence that the Stock
    // Directory message itself was lost to an earlier sequence gap.
    const InstrumentInfo* find(uint32_t stock_locate) const {
        if (stock_locate >= MAX_STOCK_LOCATE) [[unlikely]] return nullptr;
        const InstrumentInfo& info = table_[stock_locate];
        return info.known ? &info : nullptr;
    }

    // Some administrative Nasdaq messages identify an instrument by symbol
    // while carrying stock_locate zero. This bounded scan is reserved for
    // those rare messages and is never used on the order hot path.
    const InstrumentInfo* find_by_ticker(const char* ticker_8) const {
        for (const auto& info : table_) {
            if (info.known && std::memcmp(info.ticker, ticker_8, 8) == 0) {
                return &info;
            }
        }
        return nullptr;
    }

    bool is_halted(uint32_t stock_locate) const {
        const InstrumentInfo* info = find(stock_locate);
        return info != nullptr && info->trading_state == 'H';
    }

    // Lightweight data-quality counters, meant to be sampled periodically by
    // a monitoring/metrics thread - never logged synchronously on the
    // decode hot path (I/O per message would defeat the point of this whole
    // project).
    void note_unknown_instrument_reference() { ++unknown_instrument_warnings_; }
    uint64_t unknown_instrument_warnings() const { return unknown_instrument_warnings_; }
    uint64_t out_of_range_locates() const { return out_of_range_count_; }
    [[nodiscard]] uint32_t known_instrument_count() const noexcept {
        return known_instrument_count_;
    }

    template <typename Function>
    void for_each_known(Function&& function) const {
        for (uint32_t locate = 0; locate < table_.size(); ++locate) {
            if (table_[locate].known) function(locate, table_[locate]);
        }
    }

    // Exact offline restore preserves the venue-locate to dense-id mapping.
    // Records must be supplied in internal-id order into a fresh directory.
    bool restore_instrument(uint32_t stock_locate,
                            const InstrumentInfo& restored) noexcept {
        if (stock_locate >= MAX_STOCK_LOCATE || !restored.known ||
            table_[stock_locate].known ||
            restored.internal_instrument_id != next_internal_instrument_id_) {
            return false;
        }
        table_[stock_locate] = restored;
        ++next_internal_instrument_id_;
        ++known_instrument_count_;
        return true;
    }

    // Test/reset helper - not used on the hot path.
    void reset_for_testing() {
        table_.fill(InstrumentInfo{});
        unknown_instrument_warnings_ = 0;
        out_of_range_count_ = 0;
        next_internal_instrument_id_ = 0;
        known_instrument_count_ = 0;
    }

private:
    std::array<InstrumentInfo, MAX_STOCK_LOCATE> table_{};
    uint64_t unknown_instrument_warnings_ = 0;
    uint64_t out_of_range_count_ = 0;
    uint32_t next_internal_instrument_id_ = 0;
    uint32_t known_instrument_count_ = 0;
};

} // namespace protocol

#endif
