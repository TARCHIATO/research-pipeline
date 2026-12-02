#ifndef LOB_ENGINE_H
#define LOB_ENGINE_H

#include <string>
#include <cstring>
#include <array>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>
#include "OrderStructures.h"
#include "OrderPool.h"
#include "PriceBook.h"
#include "core/PublicationRing.h"
#include "core/LatencyProfiler.h"
#include "core/MethodTrace.h"
#include "core/NormalizedEventCommitter.h"
#include "core/StateDigest.h"
#include "lob/domain/Result.h"
#include "utils/BoundedHashMap.h"
#include "utils/Endian.h"

class LobEngine {
public:

    struct SnapshotInstrument {
        uint16_t stock_id;
        uint64_t ticker;
        char trading_state;
        uint32_t last_trade_price;
        uint64_t cumulative_volume;
        lob::domain::Price::Scale price_scale = 4;
        uint64_t round_lot_size = 0;
    };

    struct SnapshotOrder {
        uint64_t order_id;
        uint32_t price;
        uint32_t shares;
        uint16_t stock_id;
        char side;
        std::array<char, 8> participant;
    };

    // Value-only diagnostic view used by additive export surfaces. Returning
    // a copy keeps the intrusive Order object and its lifetime private to the
    // owner thread.
    struct OrderView final {
        uint64_t order_id = 0;
        uint32_t price = 0;
        uint32_t shares = 0;
        uint16_t stock_id = 0;
        lob::domain::Price::Scale price_scale = 4;
        char side = 0;
        std::array<char, 8> participant{};
    };

    enum class ConsistencyError : uint8_t {
        None,
        InvalidIndexEntry,
        InvalidBookStructure,
        InvalidBookEntry,
        MembershipMismatch,
    };

    struct ConsistencyReport {
        ConsistencyError error = ConsistencyError::None;
        std::size_t indexed_orders = 0;
        std::size_t book_orders = 0;
        std::size_t price_levels = 0;

        [[nodiscard]] bool valid() const noexcept {
            return error == ConsistencyError::None;
        }
    };

    template <typename Value>
    struct StampedState {
        lob::domain::SourceContext context;
        Value value;
    };

    static constexpr std::size_t regulatory_status_kind_count = 6;
    static constexpr std::size_t reference_price_kind_count = 4;
    static constexpr std::size_t operational_market_count = 3;

    struct InstrumentAuxiliaryState {
        std::optional<StampedState<lob::domain::InstrumentDirectoryEvent>> directory;
        std::optional<StampedState<lob::domain::TradingStatusEvent>> trading_status;
        std::array<std::optional<StampedState<lob::domain::RegulatoryStatusEvent>>,
                   regulatory_status_kind_count> regulatory_status{};
        std::optional<StampedState<lob::domain::ImbalanceEvent>> imbalance;
        std::array<std::optional<StampedState<lob::domain::ReferencePriceEvent>>,
                   reference_price_kind_count> reference_prices{};
        std::optional<StampedState<lob::domain::IpoQuotingPeriodEvent>> ipo_quoting;
        std::optional<StampedState<lob::domain::AuctionCollarEvent>> auction_collar;
        std::array<std::optional<StampedState<lob::domain::OperationalHaltEvent>>,
                   operational_market_count> operational_halts{};
        std::optional<StampedState<lob::domain::DirectListingPriceDiscoveryEvent>>
            direct_listing;
    };

    struct MarketAuxiliaryState {
        std::optional<StampedState<lob::domain::CircuitBreakerThresholdEvent>>
            circuit_breaker_thresholds;
        std::array<std::optional<StampedState<lob::domain::RegulatoryStatusEvent>>,
                   regulatory_status_kind_count> regulatory_status{};
    };

    struct ParticipantPositionKey {
        uint16_t stock_id = 0;
        std::array<char, 8> participant{};
        friend bool operator==(const ParticipantPositionKey&,
                               const ParticipantPositionKey&) = default;
    };

    struct ParticipantPositionKeyHash {
        [[nodiscard]] std::size_t operator()(
            const ParticipantPositionKey& key) const noexcept {
            uint64_t hash = UINT64_C(1469598103934665603);
            hash = (hash ^ key.stock_id) * UINT64_C(1099511628211);
            for (const char byte : key.participant) {
                hash = (hash ^ static_cast<uint8_t>(byte)) *
                       UINT64_C(1099511628211);
            }
            return static_cast<std::size_t>(hash);
        }
    };

    using ParticipantPositionState =
        StampedState<lob::domain::MarketParticipantPositionEvent>;
    using ParticipantPositionMap = lob::utils::BoundedHashMap<
        ParticipantPositionKey, ParticipantPositionState,
        ParticipantPositionKeyHash>;

    enum class MatchKind : uint8_t { DisplayedExecution, NonCrossTrade, CrossTrade };
    struct MatchState {
        uint16_t stock_id = 0;
        MatchKind kind = MatchKind::DisplayedExecution;
        char side = 0;
        bool printable = false;
        bool broken = false;
        bool has_order_id = false;
        uint64_t order_id = 0;
        uint64_t quantity = 0;
        uint32_t price = 0;
        uint64_t feed_sequence = 0;
        uint64_t exchange_timestamp = 0;
        uint64_t broken_feed_sequence = 0;
    };
    using MatchMap = lob::utils::BoundedHashMap<uint64_t, MatchState>;

    // Maximum supported instruments
    static constexpr uint16_t MAX_TICKERS = 8192;

    explicit LobEngine(std::size_t initial_order_capacity = 1'000'000,
                       std::size_t active_order_capacity = 1u << 20,
                       core::PublicationChannel* publication_channel = nullptr,
                       std::size_t participant_position_capacity = 0,
                       std::size_t match_capacity = 0)
        : pool(std::max(initial_order_capacity, active_order_capacity)),
          order_map(active_order_capacity),
          publication_channel_(publication_channel),
          auxiliary_state_(MAX_TICKERS),
          participant_positions_(resolved_capacity(
              participant_position_capacity, active_order_capacity)),
          matches_(resolved_capacity(match_capacity, active_order_capacity)),
          next_stock_id(0) {}

    // Disable copy semantics to preserve engine state consistency.
    LobEngine(const LobEngine&) = delete;
    LobEngine& operator=(const LobEngine&) = delete;

    // Convert ITCH 8-byte ticker representation into a dense integer ID using a zero-allocation flat array scan
    inline uint16_t get_stock_id(const char* stock_ptr) {
        // uint64_t ticker_int = 0;
        // std::memcpy(&ticker_int, stock_ptr, 8);

        // Read 8 bytes directly into a 64-bit register (Zero overhead)
        uint64_t ticker_int = load_unaligned<uint64_t>(stock_ptr);

        // #pragma GCC unroll 4 tells the compiler to check 4 tickers per iteration natively
        #pragma GCC unroll 4

        // Since the number of traded symbols in an active session is small (bounded by MAX_TICKERS),
        // a linear scan over a contiguous cache array is significantly faster than hashing 
        // due to zero hash calculation overhead and perfect L1/L2 cache locality
        for (uint16_t i = 0; i < next_stock_id; ++i) {
            if (ticker_cache[i] == ticker_int) [[likely]] {
                return i;
            }
        }

        uint16_t new_id = next_stock_id++;

        if (new_id >= MAX_TICKERS) [[unlikely]] {
            throw std::runtime_error("Maximum number of tickers reached.");
        }

        ticker_cache[new_id] = ticker_int;
        books[new_id].set_symbol(std::string_view(stock_ptr, 8));
        instrument_known_[new_id] = true;
        price_scale_[new_id] = 4;

        return new_id;
    }

    // // String helper for testing/debug access
    // inline uint16_t get_stock_id(const std::string& ticker) {
    //     std::string t = ticker;
    //     // resize is O(1) allocation whereas a while loop with += causes multiple reallocations
    //     t.resize(8, ' ');
    //     return get_stock_id(t.c_str());
    // }
    // Change from const std::string& to std::string_view
    inline uint16_t get_stock_id(std::string_view ticker) {
        // std::string_view allows us to read without allocating
        char temp[8] = {' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
        std::memcpy(temp, ticker.data(), std::min<size_t>(8, ticker.size()));
        return get_stock_id(temp);
    }

    // Process ITCH Add Order messages ('A' and 'F')
    inline void on_add_order(uint64_t order_id, char side, uint32_t shares, const char* stock_ptr,
                              uint32_t price, uint64_t exchange_timestamp = 0) noexcept {
        METHOD_TRACE("LobEngine::on_add_order");
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        if ((side != 'B' && side != 'S') || shares == 0 || order_map.full() ||
            order_map.find(order_id) != nullptr) {
            return;
        }
        const uint16_t stock_id = get_stock_id(stock_ptr);
        if (!insert_order_for_stock(order_id, side, shares, stock_id, price)) {
            return;
        }
        publish_event(BookEventType::ADD, stock_id, side, 0, shares, price,
                      order_id, 0, exchange_timestamp, stock_ptr);
    }

    // Process ITCH Order Executed messages ('E')
    inline void on_order_executed(uint64_t order_id, uint32_t executed_shares,
                                  uint64_t exchange_timestamp = 0,
                                  uint64_t match_number = 0) noexcept {
        METHOD_TRACE("LobEngine::on_order_executed");
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        Order* o = order_map.find(order_id);

        if (!o) [[unlikely]]
            return;

        if (executed_shares == 0 || executed_shares > o->shares) [[unlikely]]
            return;

        // Capture identity before a possible recycle invalidates the pointer.
        uint16_t stock_id = o->stock_id;
        char side = o->side;

        if (o->shares <= executed_shares) [[unlikely]] {
            remove_and_recycle(o);
        }
        else [[likely]] {
            o->shares -= executed_shares;
        }

        publish_event(BookEventType::EXECUTE, stock_id, side, 0, executed_shares, 0,
                      order_id, match_number, exchange_timestamp, nullptr);
    }

    // Process ITCH Order Cancel messages ('X')
    inline void on_order_cancel(uint64_t order_id, uint32_t canceled_shares, uint64_t exchange_timestamp = 0) noexcept {
        METHOD_TRACE("LobEngine::on_order_cancel");
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        Order* o = order_map.find(order_id);

        if (!o) [[unlikely]]
            return;

        if (canceled_shares == 0 || canceled_shares > o->shares) [[unlikely]]
            return;

        uint16_t stock_id = o->stock_id;
        char side = o->side;

        // If the cancellation size is greater than or equal to the remaining shares, delete the order entirely
        if (o->shares <= canceled_shares) [[unlikely]] {
            remove_and_recycle(o);
        }
        else [[likely]] {
            // Otherwise, simply reduce the order's size (maintaining its time priority in the queue)
            o->shares -= canceled_shares;
        }

        publish_event(BookEventType::CANCEL, stock_id, side, 0, canceled_shares, 0,
                      order_id, 0, exchange_timestamp, nullptr);
    }

    // Process ITCH Order Delete messages ('D')
    // Instantly removes an order from the book regardless of its remaining shares
    inline void on_order_delete(uint64_t order_id, uint64_t exchange_timestamp = 0) noexcept {
        METHOD_TRACE("LobEngine::on_order_delete");
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        Order* o = order_map.find(order_id);

        if (!o) [[unlikely]]
            return;

        uint16_t stock_id = o->stock_id;
        char side = o->side;

        remove_and_recycle(o);

        publish_event(BookEventType::DELETE, stock_id, side, 0, 0, 0,
                      order_id, 0, exchange_timestamp, nullptr);
    }

    // Process ITCH Order Replace messages ('U')
    // A replace acts as an atomic delete of the old order and an add of a new order
    inline void on_order_replace(uint64_t original_order_id, uint64_t new_order_id, uint32_t shares,
                                  uint32_t price, uint64_t exchange_timestamp = 0) noexcept {
        METHOD_TRACE("LobEngine::on_order_replace");
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        Order* orig_o = order_map.find(original_order_id);

        if (!orig_o) [[unlikely]]
            return;

        if (shares == 0 ||
            (new_order_id != original_order_id && order_map.find(new_order_id) != nullptr)) {
            return;
        }

        // Preserve the compact instrument id before the original order is destroyed.
        char side = orig_o->side;
        uint16_t stock_id = orig_o->stock_id;
        const std::array<char, 8> participant = orig_o->participant;

        // Reclaim the old order's memory
        remove_and_recycle(orig_o);

        // Allocate and insert the new order with updated parameters (losing original time priority)
        if (!insert_order_for_stock(
                new_order_id, side, shares, stock_id, price,
                std::string_view(participant.data(), participant.size()))) {
            return;
        }

        publish_event(BookEventType::REPLACE, stock_id, side, 0, shares, price,
                      original_order_id, new_order_id, exchange_timestamp,
                      reinterpret_cast<const char*>(&ticker_cache[stock_id]));
    }

    // Output the current BBO (Best Bid and Offer) for a specific symbol
    void print_book_state(std::string_view ticker) {
        uint16_t id = get_stock_id(ticker);
        books[id].print_top_of_book();
    }

    // Retrieve the current highest bid price for a given instrument
    uint32_t get_best_bid(std::string_view ticker) {
        uint16_t id = get_stock_id(ticker);
        return books[id].get_best_bid();
    }

    // Retrieve the current lowest ask price for a given instrument
    uint32_t get_best_ask(std::string_view ticker) {
        uint16_t id = get_stock_id(ticker);
        return books[id].get_best_ask();
    }

    // Retrieve the remaining shares for a specific active order in O(1) time
    uint32_t get_order_shares(uint64_t order_id) {
        Order* o = order_map.find(order_id);
        return o ? o->shares : 0;
    }

    [[nodiscard]] std::string_view get_order_participant(uint64_t order_id) const noexcept {
        const Order* order = order_map.find(order_id);
        if (order == nullptr) return {};
        std::size_t size = 0;
        while (size < order->participant.size() && order->participant[size] != 0) ++size;
        return {order->participant.data(), size};
    }

    // Process ITCH Trading Action messages ('H') - halts, pauses, resumes.
    //
    // Deliberately does NOT reject or filter subsequent order messages for a
    // halted instrument: this engine mirrors exchange-reported book state,
    // and the exchange itself continues to send certain order message types
    // during some halt/pause states (e.g. quotation-only periods). Silently
    // dropping order flow here would desynchronize the mirror from ground
    // truth. Downstream consumers (risk checks, execution logic) are
    // expected to call is_halted() themselves before acting on the book.
    inline void on_trading_state_change(const char* stock_ptr, char trading_state, uint64_t exchange_timestamp = 0) noexcept {
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        uint16_t stock_id = get_stock_id(stock_ptr);
        trading_state_[stock_id] = trading_state;

        publish_event(BookEventType::TRADING_STATE, stock_id, 0, trading_state, 0, 0,
                      0, 0, exchange_timestamp, stock_ptr);
    }

    inline bool is_halted(uint16_t stock_id) const noexcept {
        return trading_state_[stock_id] == 'H';
    }

    bool is_halted(std::string_view ticker) {
        uint16_t id = get_stock_id(ticker);
        return is_halted(id);
    }

    // Process ITCH Trade messages ('P') - a non-displayed order executed and
    // printed to the tape. Never touches the resting book (order_id/side are
    // accepted for future tape/audit consumers but intentionally unused
    // here); only updates last-trade price and cumulative volume.
    inline void on_trade(const char* stock_ptr, uint64_t order_id, char side,
                          uint32_t shares, uint32_t price, uint64_t match_number,
                          uint64_t exchange_timestamp = 0) noexcept {
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        uint16_t stock_id = get_stock_id(stock_ptr);
        last_trade_price_[stock_id] = price;
        cumulative_volume_[stock_id] += shares;

        publish_event(BookEventType::TRADE, stock_id, side, 0, shares, price,
                      order_id, match_number, exchange_timestamp, stock_ptr);
    }

    // Process ITCH Cross Trade messages ('Q') - auction result. Also never
    // touches the resting book.
    inline void on_cross_trade(const char* stock_ptr, uint64_t shares, uint32_t cross_price,
                                uint64_t match_number, char cross_type,
                                uint64_t exchange_timestamp = 0) noexcept {
        core::ScopedLatencyTimer timer(core::LatencyStage::BOOK_UPDATE);
        uint16_t stock_id = get_stock_id(stock_ptr);
        last_trade_price_[stock_id] = cross_price;
        cumulative_volume_[stock_id] += shares;

        // cross_type is carried in BookEvent::side (documented on the field
        // itself) rather than adding a dedicated byte only CROSS_TRADE uses.
        publish_event(BookEventType::CROSS_TRADE, stock_id, cross_type, 0, shares, cross_price,
                      0, match_number, exchange_timestamp, stock_ptr);
    }

    // Last printed trade price for a symbol (0 if no trade/cross has been
    // seen yet). 4 implicit decimal places, same convention as book prices.
    uint32_t get_last_trade_price(std::string_view ticker) {
        uint16_t id = get_stock_id(ticker);
        return last_trade_price_[id];
    }

    uint64_t get_cumulative_volume(std::string_view ticker) {
        uint16_t id = get_stock_id(ticker);
        return cumulative_volume_[id];
    }

    // Explicit startup prewarming for instruments known from a directory or snapshot
	// The default engine keeps inactive books allocation-free
    void reserve_price_levels(std::string_view ticker, std::size_t levels_per_side) {
        books[get_stock_id(ticker)].reserve_price_levels(levels_per_side);
    }

    std::size_t memory_footprint_bytes() const noexcept {
        std::size_t bytes = pool.memory_bytes() + order_map.memory_bytes() +
                            participant_positions_.memory_bytes() +
                            matches_.memory_bytes();
        for (const auto& book : books) bytes += book.memory_bytes();
        return bytes;
    }

    static constexpr std::size_t order_size_bytes() noexcept { return sizeof(Order); }
    std::size_t active_order_capacity() const noexcept { return order_map.capacity(); }
    // Compatibility accessor retained while external callers migrate to the
    // semantic active-order capacity name.
    std::size_t order_map_capacity() const noexcept { return active_order_capacity(); }
    std::size_t active_order_count() const noexcept { return order_map.size(); }

    [[nodiscard]] std::optional<OrderView> order_view(
        uint64_t order_id) const noexcept {
        const Order* order = order_map.find(order_id);
        if (order == nullptr) return std::nullopt;
        return OrderView{order->order_id, order->price, order->shares,
                         order->stock_id, price_scale_[order->stock_id],
                         order->side, order->participant};
    }

    uint16_t instrument_count() const noexcept { return next_stock_id; }

    [[nodiscard]] std::optional<std::string_view> instrument_symbol(
        uint16_t stock_id) const noexcept {
        if (stock_id >= next_stock_id || !instrument_known_[stock_id]) {
            return std::nullopt;
        }
        return std::string_view{
            reinterpret_cast<const char*>(&ticker_cache[stock_id]), 8};
    }

    [[nodiscard]] const InstrumentAuxiliaryState* auxiliary_state(
        uint16_t stock_id) const noexcept {
        return stock_id < next_stock_id && instrument_known_[stock_id]
                   ? &auxiliary_state_[stock_id]
                   : nullptr;
    }

    [[nodiscard]] const MarketAuxiliaryState& market_auxiliary_state() const noexcept {
        return market_auxiliary_state_;
    }

    [[nodiscard]] const ParticipantPositionState* participant_position(
        uint16_t stock_id, std::string_view participant) const noexcept {
        if (stock_id >= next_stock_id || !instrument_known_[stock_id] ||
            participant.empty() || participant.size() > 8) {
            return nullptr;
        }
        return participant_positions_.find(
            participant_position_key(stock_id, participant));
    }

    [[nodiscard]] std::size_t participant_position_count() const noexcept {
        return participant_positions_.size();
    }

    [[nodiscard]] const MatchState* match_state(uint64_t match_id) const noexcept {
        return matches_.find(match_id);
    }

    [[nodiscard]] std::size_t match_count() const noexcept { return matches_.size(); }

    // Expensive offline audit intended for replay validation, snapshots, tests,
    // and operational diagnostics. It is never called from the market-data hot
    // path and may allocate temporary pointer vectors.
    [[nodiscard]] ConsistencyReport check_consistency() const {
        ConsistencyReport report;
        report.indexed_orders = order_map.size();
        std::vector<const Order*> indexed;
        std::vector<const Order*> queued;
        indexed.reserve(report.indexed_orders);
        queued.reserve(report.indexed_orders);

        bool index_valid = true;
        order_map.for_each_active([&](const Order& order) {
            if (order_map.find(order.order_id) != &order || order.shares == 0 ||
                (order.side != 'B' && order.side != 'S') ||
                order.stock_id >= next_stock_id || !instrument_known_[order.stock_id]) {
                index_valid = false;
            }
            indexed.push_back(&order);
        });
        if (!index_valid || indexed.size() != report.indexed_orders) {
            report.error = ConsistencyError::InvalidIndexEntry;
            return report;
        }

        bool book_entry_valid = true;
        for (std::size_t id = 0; id < books.size(); ++id) {
            report.price_levels += books[id].price_level_count();
            if (!instrument_known_[id] && books[id].price_level_count() != 0) {
                report.error = ConsistencyError::InvalidBookEntry;
                return report;
            }
            if (!books[id].for_each_order_checked(order_map.capacity(),
                    [&](const Order& order) {
                        if (order.stock_id != id ||
                            order_map.find(order.order_id) != &order) {
                            book_entry_valid = false;
                        }
                        queued.push_back(&order);
                    })) {
                report.error = ConsistencyError::InvalidBookStructure;
                return report;
            }
        }
        report.book_orders = queued.size();
        if (!book_entry_valid) {
            report.error = ConsistencyError::InvalidBookEntry;
            return report;
        }

        const auto pointer_less = std::less<const Order*>{};
        std::sort(indexed.begin(), indexed.end(), pointer_less);
        std::sort(queued.begin(), queued.end(), pointer_less);
        if (indexed != queued) {
            report.error = ConsistencyError::MembershipMismatch;
        }
        return report;
    }

    // Canonical SHA-256 over logical reconstruction state. Pointer values,
    // container capacities, and opaque-index bucket placement are excluded.
    // Price priority and FIFO order are included through checked book traversal.
    [[nodiscard]] std::optional<core::StateDigest> state_digest() const {
        if (!check_consistency().valid()) return std::nullopt;

        core::StateDigestBuilder digest;
        static constexpr char domain[] = "LOBSTATE";
        digest.bytes(domain, sizeof(domain) - 1);
        digest.u32(core::StateDigest::schema_version);
        digest.u8(static_cast<uint8_t>(validity_));
        digest.u16(next_stock_id);
        digest.u64(order_map.size());

        for (uint16_t id = 0; id < next_stock_id; ++id) {
            digest.u8(0x49);  // Instrument record.
            digest.u16(id);
            digest.u8(instrument_known_[id] ? 1 : 0);
            if (!instrument_known_[id]) continue;
            digest.bytes(&ticker_cache[id], sizeof(ticker_cache[id]));
            digest.u8(static_cast<uint8_t>(trading_state_[id]));
            digest.u8(static_cast<uint8_t>(price_scale_[id]));
            digest.u64(round_lot_size_[id]);
            digest.u32(last_trade_price_[id]);
            digest.u64(cumulative_volume_[id]);
            digest_instrument_auxiliary(digest, auxiliary_state_[id]);

            const bool traversed = books[id].for_each_order_checked(
                order_map.capacity(), [&](const Order& order) {
                    digest.u8(0x4f);  // Order record in price/FIFO order.
                    digest.u64(order.order_id);
                    digest.u8(static_cast<uint8_t>(order.side));
                    digest.u32(order.price);
                    digest.u32(order.shares);
                    digest.bytes(order.participant.data(), order.participant.size());
                });
            if (!traversed) return std::nullopt;
            digest.u8(0x45);  // End of instrument orders.
        }
        digest_market_auxiliary(digest, market_auxiliary_state_);
        digest_participant_positions(digest);
        digest_matches(digest);
        digest.u8(0xff);
        return digest.finish();
    }

    [[nodiscard]] lob::domain::StateValidity validity() const noexcept {
        return validity_;
    }

    [[nodiscard]] lob::domain::TransitionResult complete_recovery() {
        if (validity_ != lob::domain::StateValidity::Recovering) {
            return lob::domain::TransitionResult::rejected(
                validity_, lob::domain::ErrorCode::InvalidFieldValue);
        }
        if (!check_consistency().valid()) {
            return quarantine(lob::domain::ErrorCode::InvariantViolation);
        }
        const auto before = validity_;
        validity_ = lob::domain::StateValidity::Valid;
        return lob::domain::TransitionResult::recovery_completed(before);
    }

    // Apply one protocol-independent event after adapter validation. Legacy
    // handlers remain the optimized mutation implementation during Phase 1;
    // this boundary owns domain validation and explicit transition results.
    [[nodiscard]] lob::domain::TransitionResult apply(
        const lob::domain::NormalizedEvent& event) noexcept {
        return std::visit([this, &event](const auto& payload) noexcept {
            return apply_payload(payload, event.context);
        }, event.payload);
    }

    // The authoritative mutation occurs before durable commit so rejected
    // transitions are never journaled. Official BookEvent publication is held
    // locally until commit succeeds. A failed commit quarantines the mutated
    // in-memory state and discards its publications; restart therefore returns
    // to the last committed event rather than exposing an uncommitted update.
    [[nodiscard]] lob::domain::TransitionResult apply_with_commit(
        const lob::domain::NormalizedEvent& event,
        core::INormalizedEventCommitter& committer) noexcept {
        using lob::domain::ErrorCode;
        using lob::domain::EventKind;
        using lob::domain::StateValidity;
        using lob::domain::TransitionStatus;

        if (validity_ == StateValidity::Quarantined ||
            validity_ == StateValidity::Closed) {
            return blocked_result();
        }
        if (commit_apply_active_) {
            return quarantine(ErrorCode::InvariantViolation);
        }
        commit_apply_active_ = true;
        std::array<BookEvent, 2> staged{};
        staged_publications_ = staged.data();
        staged_publication_capacity_ = staged.size();
        staged_publication_count_ = 0;
        staged_publication_overflow_ = false;

        const auto transition = apply(event);
        staged_publications_ = nullptr;
        staged_publication_capacity_ = 0;
        const bool accepted = transition.status() == TransitionStatus::Applied ||
            (transition.status() == TransitionStatus::Ignored &&
             event.kind() == EventKind::AdapterExtension);
        if (!accepted) {
            staged_publication_count_ = 0;
            commit_apply_active_ = false;
            return transition;
        }
        if (staged_publication_overflow_) {
            staged_publication_count_ = 0;
            commit_apply_active_ = false;
            return quarantine(ErrorCode::InvariantViolation);
        }
        if (!committer.commit(event)) {
            staged_publication_count_ = 0;
            commit_apply_active_ = false;
            return quarantine(ErrorCode::PersistenceFailure);
        }

        const std::size_t publication_count = staged_publication_count_;
        staged_publication_count_ = 0;
        commit_apply_active_ = false;
        if (publication_channel_ != nullptr) {
            for (std::size_t index = 0; index < publication_count; ++index) {
                (void)publication_channel_->try_publish(staged[index]);
            }
        }
        return transition;
    }

    [[nodiscard]] lob::domain::TransitionResult handle_error(
        const lob::domain::ProcessingError& error) noexcept {
        using lob::domain::ErrorClass;
        switch (error.classification) {
        case ErrorClass::ExpectedCondition:
            return lob::domain::TransitionResult::ignored(validity_, error.code);
        case ErrorClass::RecoverableAnomaly: {
            const auto before = validity_;
            validity_ = lob::domain::StateValidity::Recovering;
            return lob::domain::TransitionResult::recovery_required(before, error.code);
        }
        case ErrorClass::RejectedStatePreserved:
            return lob::domain::TransitionResult::rejected(validity_, error.code);
        case ErrorClass::StateThreatening:
        case ErrorClass::ProcessOrDurabilityFailure:
            return quarantine(error.code);
        }
        return quarantine(lob::domain::ErrorCode::InvariantViolation);
    }

    // Runtime wiring is deliberately explicit: startup replay can use a null
    // publisher and attach the live publication channel only after state is
    // coherent.
    void set_publication_channel(core::PublicationChannel* publication_channel) noexcept {
        publication_channel_ = publication_channel;
    }

    template <typename InstrumentFunction, typename OrderFunction>
    void for_each_snapshot_record(InstrumentFunction&& instrument_function,
                                  OrderFunction&& order_function) const {
        for (uint16_t id = 0; id < next_stock_id; ++id) {
            if (!instrument_known_[id]) continue;
            instrument_function(SnapshotInstrument{
                id, ticker_cache[id], trading_state_[id], last_trade_price_[id],
                cumulative_volume_[id], price_scale_[id], round_lot_size_[id]});
            (void)books[id].for_each_order_checked(
                order_map.capacity(), [&](const Order& order) {
                    order_function(SnapshotOrder{
                        order.order_id, order.price, order.shares, order.stock_id,
                        order.side, order.participant});
                });
        }
    }

    template <typename Function>
    void for_each_participant_position(Function&& function) const {
        participant_positions_.for_each(
            [&](const ParticipantPositionKey& key,
                const ParticipantPositionState& state) { function(key, state); });
    }

    template <typename Function>
    void for_each_match(Function&& function) const {
        matches_.for_each([&](uint64_t id, const MatchState& state) {
            function(id, state);
        });
    }

    // Restore APIs are deliberately separate from the live ITCH handlers:
    // restart code can rebuild state without generating a second publication
    // stream or pretending that historical events are new market data.
    bool restore_instrument(const SnapshotInstrument& instrument) noexcept {
        if (validity_ != lob::domain::StateValidity::Initializing ||
            instrument.stock_id >= MAX_TICKERS ||
            instrument_known_[instrument.stock_id] ||
            instrument.price_scale > lob::domain::Price::maximum_scale) {
            return false;
        }
        for (uint16_t existing = 0; existing < next_stock_id; ++existing) {
            if (instrument_known_[existing] &&
                ticker_cache[existing] == instrument.ticker) {
                return false;
            }
        }
        if (instrument.stock_id >= next_stock_id) next_stock_id = instrument.stock_id + 1;
        ticker_cache[instrument.stock_id] = instrument.ticker;
        trading_state_[instrument.stock_id] = instrument.trading_state;
        last_trade_price_[instrument.stock_id] = instrument.last_trade_price;
        cumulative_volume_[instrument.stock_id] = instrument.cumulative_volume;
        books[instrument.stock_id].set_symbol(
            std::string_view(reinterpret_cast<const char*>(&instrument.ticker), 8));
        instrument_known_[instrument.stock_id] = true;
        price_scale_[instrument.stock_id] = instrument.price_scale;
        round_lot_size_[instrument.stock_id] = instrument.round_lot_size;
        return true;
    }

    bool restore_order(const SnapshotOrder& snapshot) noexcept {
        if (validity_ != lob::domain::StateValidity::Initializing ||
            snapshot.stock_id >= next_stock_id ||
            !instrument_known_[snapshot.stock_id] || snapshot.shares == 0 ||
            (snapshot.side != 'B' && snapshot.side != 'S') || order_map.full() ||
            order_map.find(snapshot.order_id) != nullptr) {
            return false;
        }
        return insert_order_for_stock(snapshot.order_id, snapshot.side, snapshot.shares,
                                      snapshot.stock_id, snapshot.price,
                                      std::string_view(snapshot.participant.data(),
                                                       snapshot.participant.size()));
    }

    // Complete-state restore is an offline transaction: callers must use a
    // fresh, unpublished engine and discard it if any operation returns false.
    bool restore_instrument_auxiliary(
        uint16_t stock_id, const InstrumentAuxiliaryState& state) noexcept {
        if (validity_ != lob::domain::StateValidity::Initializing ||
            stock_id >= next_stock_id || !instrument_known_[stock_id] ||
            !instrument_auxiliary_empty(auxiliary_state_[stock_id])) {
            return false;
        }
        if (state.directory &&
            (state.directory->value.instrument_id.value() != stock_id ||
             state.directory->value.price_scale != price_scale_[stock_id] ||
             state.directory->value.round_lot_size.value() !=
                 round_lot_size_[stock_id])) {
            return false;
        }
        const auto belongs = [stock_id](const auto& stamped) {
            return !stamped || stamped->value.instrument_id.value() == stock_id;
        };
        if (!belongs(state.trading_status) || !belongs(state.imbalance) ||
            !belongs(state.ipo_quoting) || !belongs(state.auction_collar) ||
            !belongs(state.direct_listing)) {
            return false;
        }
        for (const auto& value : state.regulatory_status) {
            if (value && (!value->value.instrument_id ||
                          value->value.instrument_id->value() != stock_id)) return false;
        }
        for (const auto& value : state.reference_prices) {
            if (!belongs(value)) return false;
        }
        for (const auto& value : state.operational_halts) {
            if (!belongs(value)) return false;
        }

        core::PublicationChannel* publisher = publication_channel_;
        publication_channel_ = nullptr;
        bool valid = true;
        auto restore = [&](const auto& stamped) {
            if (valid && stamped) {
                valid = apply({stamped->context, stamped->value}).status() ==
                        lob::domain::TransitionStatus::Applied;
            }
        };
        restore(state.directory);
        restore(state.trading_status);
        for (const auto& value : state.regulatory_status) restore(value);
        restore(state.imbalance);
        for (const auto& value : state.reference_prices) restore(value);
        restore(state.ipo_quoting);
        restore(state.auction_collar);
        for (const auto& value : state.operational_halts) restore(value);
        restore(state.direct_listing);
        publication_channel_ = publisher;
        return valid;
    }

    bool restore_market_auxiliary(const MarketAuxiliaryState& state) noexcept {
        if (validity_ != lob::domain::StateValidity::Initializing ||
            !market_auxiliary_empty(market_auxiliary_state_)) return false;
        for (const auto& value : state.regulatory_status) {
            if (value && value->value.instrument_id) return false;
        }
        bool valid = true;
        auto restore = [&](const auto& stamped) {
            if (valid && stamped) {
                valid = apply({stamped->context, stamped->value}).status() ==
                        lob::domain::TransitionStatus::Applied;
            }
        };
        restore(state.circuit_breaker_thresholds);
        for (const auto& value : state.regulatory_status) restore(value);
        return valid;
    }

    bool restore_participant_position(
        const ParticipantPositionKey& key,
        const ParticipantPositionState& state) noexcept {
        const auto participant = state.value.participant.view();
        if (validity_ != lob::domain::StateValidity::Initializing ||
            key.stock_id >= next_stock_id || !instrument_known_[key.stock_id] ||
            state.value.instrument_id.value() != key.stock_id || participant.empty() ||
            participant.size() > key.participant.size() ||
            participant_position_key(key.stock_id, participant) != key ||
            state.value.primary_market_maker >
                lob::domain::PrimaryMarketMaker::Yes) {
            return false;
        }
        return participant_positions_.insert(key, state) ==
               ParticipantPositionMap::InsertResult::Inserted;
    }

    bool restore_match(uint64_t match_id, const MatchState& state) noexcept {
        if (validity_ != lob::domain::StateValidity::Initializing ||
            state.stock_id >= next_stock_id || !instrument_known_[state.stock_id] ||
            state.kind > MatchKind::CrossTrade || (!state.broken &&
            state.broken_feed_sequence != 0) ||
            (!state.has_order_id && state.order_id != 0)) {
            return false;
        }
        const bool order_side = state.side == 'B' || state.side == 'S';
        const bool cross_side = state.side == 'O' || state.side == 'C' ||
                                state.side == 'H' || state.side == 'I' ||
                                state.side == 'E';
        switch (state.kind) {
        case MatchKind::DisplayedExecution:
            if (!order_side || !state.has_order_id || state.quantity == 0) return false;
            break;
        case MatchKind::NonCrossTrade:
            if (!order_side || !state.printable || state.quantity == 0) return false;
            break;
        case MatchKind::CrossTrade:
            if (!cross_side || !state.printable || state.has_order_id) return false;
            break;
        }
        return matches_.insert(match_id, state) == MatchMap::InsertResult::Inserted;
    }

    bool restore_validity(lob::domain::StateValidity validity) noexcept {
        if (validity_ != lob::domain::StateValidity::Initializing ||
            (validity != lob::domain::StateValidity::Valid &&
             validity != lob::domain::StateValidity::Closed) ||
            !check_consistency().valid()) {
            return false;
        }
        validity_ = validity;
        return true;
    }

private:
    using TransitionResult = lob::domain::TransitionResult;
    using ErrorCode = lob::domain::ErrorCode;
    using StateValidity = lob::domain::StateValidity;

    [[nodiscard]] TransitionResult quarantine(ErrorCode error) noexcept {
        const StateValidity before = validity_;
        validity_ = StateValidity::Quarantined;
        return TransitionResult::quarantined(before, error);
    }

    [[nodiscard]] bool can_mutate() const noexcept {
        return validity_ != StateValidity::Quarantined &&
               validity_ != StateValidity::Closed;
    }

    [[nodiscard]] bool valid_quantity(lob::domain::Quantity quantity) const noexcept {
        return quantity.value() > 0 &&
               quantity.value() <= std::numeric_limits<uint32_t>::max();
    }

    [[nodiscard]] bool valid_price(lob::domain::Price price, uint16_t stock_id) const noexcept {
        return price.mantissa() >= 0 &&
               static_cast<uint64_t>(price.mantissa()) <=
                   std::numeric_limits<uint32_t>::max() &&
               price.scale() == price_scale_[stock_id];
    }

    [[nodiscard]] bool known_instrument(
        lob::domain::InstrumentId instrument_id) const noexcept {
        return instrument_id.value() < next_stock_id &&
               instrument_known_[instrument_id.value()];
    }

    [[nodiscard]] static bool valid_auxiliary_price(
        lob::domain::Price price, lob::domain::Price::Scale scale) noexcept {
        return price.mantissa() >= 0 && price.scale() == scale;
    }

    [[nodiscard]] static std::optional<std::size_t> operational_market_index(
        std::string_view market) noexcept {
        if (market == "Q") return 0;
        if (market == "B") return 1;
        if (market == "X") return 2;
        return std::nullopt;
    }

    [[nodiscard]] static std::size_t resolved_capacity(
        std::size_t configured, std::size_t fallback) noexcept {
        return configured == 0 ? std::max<std::size_t>(1, fallback) : configured;
    }

    [[nodiscard]] static bool instrument_auxiliary_empty(
        const InstrumentAuxiliaryState& state) noexcept {
        if (state.directory || state.trading_status || state.imbalance ||
            state.ipo_quoting || state.auction_collar || state.direct_listing) {
            return false;
        }
        return std::none_of(state.regulatory_status.begin(),
                            state.regulatory_status.end(), [](const auto& value) {
                                return value.has_value();
                            }) &&
               std::none_of(state.reference_prices.begin(),
                            state.reference_prices.end(), [](const auto& value) {
                                return value.has_value();
                            }) &&
               std::none_of(state.operational_halts.begin(),
                            state.operational_halts.end(), [](const auto& value) {
                                return value.has_value();
                            });
    }

    [[nodiscard]] static bool market_auxiliary_empty(
        const MarketAuxiliaryState& state) noexcept {
        return !state.circuit_breaker_thresholds &&
               std::none_of(state.regulatory_status.begin(),
                            state.regulatory_status.end(), [](const auto& value) {
                                return value.has_value();
                            });
    }

    [[nodiscard]] static ParticipantPositionKey participant_position_key(
        uint16_t stock_id, std::string_view participant) noexcept {
        ParticipantPositionKey key;
        key.stock_id = stock_id;
        if (!participant.empty()) {
            std::memcpy(key.participant.data(), participant.data(),
                        std::min(participant.size(), key.participant.size()));
        }
        return key;
    }

    void recompute_last_trade_price(uint16_t stock_id) noexcept {
        uint64_t latest_sequence = 0;
        uint32_t latest_price = 0;
        matches_.for_each([&](uint64_t, const MatchState& candidate) {
            if (candidate.stock_id == stock_id && candidate.printable &&
                !candidate.broken && candidate.feed_sequence >= latest_sequence) {
                latest_sequence = candidate.feed_sequence;
                latest_price = candidate.price;
            }
        });
        last_trade_price_[stock_id] = latest_price;
    }

    template <std::size_t Capacity>
    static void digest_text(core::StateDigestBuilder& digest,
                            const lob::domain::BoundedText<Capacity>& text) noexcept {
        digest.u8(static_cast<uint8_t>(text.size()));
        digest.bytes(text.view().data(), text.size());
    }

    static void digest_price(core::StateDigestBuilder& digest,
                             lob::domain::Price price) noexcept {
        digest.u64(static_cast<uint64_t>(price.mantissa()));
        digest.u8(price.scale());
    }

    static void digest_instrument_auxiliary(
        core::StateDigestBuilder& digest,
        const InstrumentAuxiliaryState& state) noexcept {
        digest.u8(state.directory ? 1 : 0);
        if (state.directory) {
            const auto& value = state.directory->value;
            digest.u32(value.venue_instrument_id.value());
            digest_text(digest, value.symbol);
            digest.u8(value.price_scale);
            digest.u64(value.round_lot_size.value());
            digest_text(digest, value.market_category);
            digest_text(digest, value.financial_status);
            digest.u8(value.round_lots_only ? 1 : 0);
            digest_text(digest, value.issue_classification);
            digest_text(digest, value.issue_subtype);
            digest_text(digest, value.authenticity);
            digest_text(digest, value.short_sale_threshold);
            digest_text(digest, value.ipo_flag);
            digest_text(digest, value.luld_reference_price_tier);
            digest_text(digest, value.etp_flag);
            digest.u32(value.etp_leverage_factor);
            digest_text(digest, value.inverse_indicator);
        }

        digest.u8(state.trading_status ? 1 : 0);
        if (state.trading_status) {
            digest.u8(static_cast<uint8_t>(state.trading_status->value.status));
            digest_text(digest, state.trading_status->value.reason);
        }
        for (const auto& status : state.regulatory_status) {
            digest.u8(status ? 1 : 0);
            if (status) digest.u32(status->value.value);
        }

        digest.u8(state.imbalance ? 1 : 0);
        if (state.imbalance) {
            const auto& value = state.imbalance->value;
            digest.u64(value.paired_quantity.value());
            digest.u64(value.imbalance_quantity.value());
            digest.u8(static_cast<uint8_t>(value.side));
            digest_price(digest, value.far_price);
            digest_price(digest, value.near_price);
            digest_price(digest, value.current_reference_price);
            digest.u8(static_cast<uint8_t>(value.cross_type));
            digest_text(digest, value.price_variation_indicator);
        }
        for (const auto& reference : state.reference_prices) {
            digest.u8(reference ? 1 : 0);
            if (reference) digest_price(digest, reference->value.price);
        }

        digest.u8(state.ipo_quoting ? 1 : 0);
        if (state.ipo_quoting) {
            digest.u32(state.ipo_quoting->value.release_seconds_since_midnight);
            digest.u8(static_cast<uint8_t>(state.ipo_quoting->value.qualifier));
            digest_price(digest, state.ipo_quoting->value.ipo_price);
        }
        digest.u8(state.auction_collar ? 1 : 0);
        if (state.auction_collar) {
            const auto& value = state.auction_collar->value;
            digest_price(digest, value.reference_price);
            digest_price(digest, value.upper_price);
            digest_price(digest, value.lower_price);
            digest.u32(value.extension_number);
        }
        for (const auto& halt : state.operational_halts) {
            digest.u8(halt ? 1 : 0);
            if (halt) digest.u8(static_cast<uint8_t>(halt->value.status));
        }

        digest.u8(state.direct_listing ? 1 : 0);
        if (state.direct_listing) {
            const auto& value = state.direct_listing->value;
            digest.u8(value.open_eligible ? 1 : 0);
            digest_price(digest, value.minimum_allowable_price);
            digest_price(digest, value.maximum_allowable_price);
            digest_price(digest, value.near_execution_price);
            digest.u64(value.near_execution_time.value());
            digest_price(digest, value.lower_price_range_collar);
            digest_price(digest, value.upper_price_range_collar);
        }
    }

    static void digest_market_auxiliary(core::StateDigestBuilder& digest,
                                        const MarketAuxiliaryState& state) noexcept {
        digest.u8(state.circuit_breaker_thresholds ? 1 : 0);
        if (state.circuit_breaker_thresholds) {
            const auto& value = state.circuit_breaker_thresholds->value;
            digest_price(digest, value.level_one);
            digest_price(digest, value.level_two);
            digest_price(digest, value.level_three);
        }
        for (const auto& status : state.regulatory_status) {
            digest.u8(status ? 1 : 0);
            if (status) digest.u32(status->value.value);
        }
    }

    void digest_participant_positions(core::StateDigestBuilder& digest) const {
        using Entry = std::pair<ParticipantPositionKey,
                                const ParticipantPositionState*>;
        std::vector<Entry> entries;
        entries.reserve(participant_positions_.size());
        participant_positions_.for_each(
            [&](const ParticipantPositionKey& key,
                const ParticipantPositionState& state) {
                entries.emplace_back(key, &state);
            });
        std::sort(entries.begin(), entries.end(), [](const Entry& left,
                                                     const Entry& right) {
            if (left.first.stock_id != right.first.stock_id) {
                return left.first.stock_id < right.first.stock_id;
            }
            return left.first.participant < right.first.participant;
        });
        digest.u64(entries.size());
        for (const auto& [key, state] : entries) {
            digest.u16(key.stock_id);
            digest.bytes(key.participant.data(), key.participant.size());
            digest.u8(static_cast<uint8_t>(state->value.primary_market_maker));
            digest_text(digest, state->value.market_maker_mode);
            digest_text(digest, state->value.participant_state);
        }
    }

    void digest_matches(core::StateDigestBuilder& digest) const {
        using Entry = std::pair<uint64_t, const MatchState*>;
        std::vector<Entry> entries;
        entries.reserve(matches_.size());
        matches_.for_each([&](uint64_t id, const MatchState& state) {
            entries.emplace_back(id, &state);
        });
        std::sort(entries.begin(), entries.end(),
                  [](const Entry& left, const Entry& right) {
                      return left.first < right.first;
                  });
        digest.u64(entries.size());
        for (const auto& [id, state] : entries) {
            digest.u64(id);
            digest.u16(state->stock_id);
            digest.u8(static_cast<uint8_t>(state->kind));
            digest.u8(static_cast<uint8_t>(state->side));
            digest.u8(state->printable ? 1 : 0);
            digest.u8(state->broken ? 1 : 0);
            digest.u8(state->has_order_id ? 1 : 0);
            digest.u64(state->order_id);
            digest.u64(state->quantity);
            digest.u32(state->price);
        }
    }

    [[nodiscard]] TransitionResult blocked_result() const noexcept {
        return TransitionResult::quarantined(validity_,
            validity_ == StateValidity::Closed ? ErrorCode::SessionClosed
                                               : ErrorCode::InvariantViolation);
    }

    TransitionResult apply_payload(const lob::domain::InstrumentDirectoryEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        const auto id_value = event.instrument_id.value();
        const auto symbol = event.symbol.view();
        if (id_value >= MAX_TICKERS || symbol.empty() || symbol.size() > 8 ||
            event.price_scale > lob::domain::Price::maximum_scale) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        const uint16_t id = static_cast<uint16_t>(id_value);
        char padded[8] = {' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
        std::memcpy(padded, symbol.data(), symbol.size());
        const uint64_t ticker = load_unaligned<uint64_t>(padded);
        if (instrument_known_[id] && ticker_cache[id] != ticker) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        for (uint16_t existing = 0; existing < next_stock_id; ++existing) {
            if (existing != id && instrument_known_[existing] &&
                ticker_cache[existing] == ticker) {
                return quarantine(ErrorCode::InvalidFieldValue);
            }
        }
        ticker_cache[id] = ticker;
        books[id].set_symbol(std::string_view(padded, sizeof(padded)));
        instrument_known_[id] = true;
        price_scale_[id] = event.price_scale;
        round_lot_size_[id] = event.round_lot_size.value();
        if (id >= next_stock_id) next_stock_id = static_cast<uint16_t>(id + 1);
        auxiliary_state_[id].directory = StampedState<lob::domain::InstrumentDirectoryEvent>{
            context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::AddOrderEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (order_map.full()) {
            const StateValidity before = validity_;
            validity_ = StateValidity::Quarantined;
            return TransitionResult::capacity_exhausted(before);
        }
        if (event.instrument_id.value() >= next_stock_id ||
            !instrument_known_[event.instrument_id.value()]) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        if (order_map.find(event.order_id.value()) != nullptr) {
            return quarantine(ErrorCode::DuplicateOrder);
        }
        if (!valid_quantity(event.quantity) || !valid_price(event.price, id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        const char side = event.side == lob::domain::Side::Buy ? 'B' : 'S';
        const std::string_view participant = event.participant
            ? event.participant->view() : std::string_view{};
        if (!insert_order_for_stock(event.order_id.value(), side,
                                    static_cast<uint32_t>(event.quantity.value()), id,
                                    static_cast<uint32_t>(event.price.mantissa()),
                                    participant)) {
            const StateValidity before = validity_;
            validity_ = StateValidity::Quarantined;
            return TransitionResult::capacity_exhausted(before);
        }
        publish_event(BookEventType::ADD, id, side, 0, event.quantity.value(),
                      static_cast<uint32_t>(event.price.mantissa()),
                      event.order_id.value(), 0, context.exchange_timestamp.value(),
                      reinterpret_cast<const char*>(&ticker_cache[id]));
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::ExecuteOrderEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        Order* order = order_map.find(event.order_id.value());
        if (order == nullptr) return quarantine(ErrorCode::UnknownOrder);
        if (!valid_quantity(event.quantity) || event.quantity.value() > order->shares) {
            return quarantine(ErrorCode::InvalidQuantityTransition);
        }
        const bool printable = event.printable.value_or(true);
        const uint32_t execution_price = event.execution_price
            ? static_cast<uint32_t>(event.execution_price->mantissa()) : order->price;
        if (event.execution_price &&
            !valid_price(*event.execution_price, order->stock_id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        if (printable && event.quantity.value() >
                std::numeric_limits<uint64_t>::max() -
                    cumulative_volume_[order->stock_id]) {
            return quarantine(ErrorCode::InvalidQuantityTransition);
        }
        const MatchState match{
            order->stock_id, MatchKind::DisplayedExecution, order->side,
            printable, false, true, event.order_id.value(), event.quantity.value(),
            execution_price, context.feed_sequence.value(),
            context.exchange_timestamp.value(), 0};
        const auto inserted = matches_.insert(event.match_id.value(), match);
        if (inserted == MatchMap::InsertResult::Duplicate) {
            return quarantine(ErrorCode::DuplicateMatch);
        }
        if (inserted == MatchMap::InsertResult::Full) {
            const StateValidity before = validity_;
            validity_ = StateValidity::Quarantined;
            return TransitionResult::capacity_exhausted(before);
        }
        on_order_executed(event.order_id.value(),
                          static_cast<uint32_t>(event.quantity.value()),
                          context.exchange_timestamp.value(),
                          event.match_id.value());
        if (printable) {
            cumulative_volume_[match.stock_id] += match.quantity;
            last_trade_price_[match.stock_id] = match.price;
        }
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::CancelOrderEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        Order* order = order_map.find(event.order_id.value());
        if (order == nullptr) return quarantine(ErrorCode::UnknownOrder);
        if (!valid_quantity(event.quantity) || event.quantity.value() > order->shares) {
            return quarantine(ErrorCode::InvalidQuantityTransition);
        }
        on_order_cancel(event.order_id.value(),
                        static_cast<uint32_t>(event.quantity.value()),
                        context.exchange_timestamp.value());
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::DeleteOrderEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (order_map.find(event.order_id.value()) == nullptr) {
            return quarantine(ErrorCode::UnknownOrder);
        }
        on_order_delete(event.order_id.value(), context.exchange_timestamp.value());
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::ReplaceOrderEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        Order* original = order_map.find(event.original_order_id.value());
        if (original == nullptr) return quarantine(ErrorCode::UnknownOrder);
        if (order_map.find(event.new_order_id.value()) != nullptr) {
            return quarantine(ErrorCode::ReplacementCollision);
        }
        if (!valid_quantity(event.quantity) || !valid_price(event.price, original->stock_id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        on_order_replace(event.original_order_id.value(), event.new_order_id.value(),
                         static_cast<uint32_t>(event.quantity.value()),
                         static_cast<uint32_t>(event.price.mantissa()),
                         context.exchange_timestamp.value());
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::TradingStatusEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (event.instrument_id.value() >= next_stock_id ||
            !instrument_known_[event.instrument_id.value()]) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        char state = 0;
        switch (event.status) {
        case lob::domain::TradingStatus::Halted: state = 'H'; break;
        case lob::domain::TradingStatus::Trading: state = 'T'; break;
        case lob::domain::TradingStatus::Paused: state = 'P'; break;
        case lob::domain::TradingStatus::QuotationOnly: state = 'Q'; break;
        case lob::domain::TradingStatus::Unknown:
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        on_trading_state_change(reinterpret_cast<const char*>(&ticker_cache[id]), state,
                                context.exchange_timestamp.value());
        auxiliary_state_[id].trading_status =
            StampedState<lob::domain::TradingStatusEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::TradeEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (event.instrument_id.value() >= next_stock_id ||
            !instrument_known_[event.instrument_id.value()]) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        if (!valid_quantity(event.quantity) || !valid_price(event.price, id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        if (event.quantity.value() > std::numeric_limits<uint64_t>::max() -
                cumulative_volume_[id]) {
            return quarantine(ErrorCode::InvalidQuantityTransition);
        }
        const char side = event.side == lob::domain::Side::Buy ? 'B' : 'S';
        const MatchState match{
            id, MatchKind::NonCrossTrade, side, true, false,
            event.order_id.has_value(), event.order_id ? event.order_id->value() : 0,
            event.quantity.value(), static_cast<uint32_t>(event.price.mantissa()),
            context.feed_sequence.value(), context.exchange_timestamp.value(), 0};
        const auto inserted = matches_.insert(event.match_id.value(), match);
        if (inserted == MatchMap::InsertResult::Duplicate) {
            return quarantine(ErrorCode::DuplicateMatch);
        }
        if (inserted == MatchMap::InsertResult::Full) {
            const StateValidity before = validity_;
            validity_ = StateValidity::Quarantined;
            return TransitionResult::capacity_exhausted(before);
        }
        on_trade(reinterpret_cast<const char*>(&ticker_cache[id]),
                 event.order_id ? event.order_id->value() : 0, side,
                 static_cast<uint32_t>(event.quantity.value()),
                 static_cast<uint32_t>(event.price.mantissa()),
                 event.match_id.value(), context.exchange_timestamp.value());
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::CrossTradeEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (event.instrument_id.value() >= next_stock_id ||
            !instrument_known_[event.instrument_id.value()]) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        // Nasdaq Cross Trade shares are an unsigned 64-bit field and may be
        // zero when interest is insufficient to conduct a cross.
        if (!valid_price(event.price, id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        if (event.quantity.value() > std::numeric_limits<uint64_t>::max() -
                cumulative_volume_[id]) {
            return quarantine(ErrorCode::InvalidQuantityTransition);
        }
        char cross_type = 0;
        switch (event.cross_type) {
        case lob::domain::CrossType::Opening: cross_type = 'O'; break;
        case lob::domain::CrossType::Closing: cross_type = 'C'; break;
        case lob::domain::CrossType::HaltOrIpo: cross_type = 'H'; break;
        case lob::domain::CrossType::Intraday: cross_type = 'I'; break;
        case lob::domain::CrossType::Extended: cross_type = 'E'; break;
        case lob::domain::CrossType::Unknown:
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        const MatchState match{
            id, MatchKind::CrossTrade, cross_type, true, false, false, 0,
            event.quantity.value(), static_cast<uint32_t>(event.price.mantissa()),
            context.feed_sequence.value(), context.exchange_timestamp.value(), 0};
        const auto inserted = matches_.insert(event.match_id.value(), match);
        if (inserted == MatchMap::InsertResult::Duplicate) {
            return quarantine(ErrorCode::DuplicateMatch);
        }
        if (inserted == MatchMap::InsertResult::Full) {
            const StateValidity before = validity_;
            validity_ = StateValidity::Quarantined;
            return TransitionResult::capacity_exhausted(before);
        }
        on_cross_trade(reinterpret_cast<const char*>(&ticker_cache[id]),
                       event.quantity.value(),
                       static_cast<uint32_t>(event.price.mantissa()),
                       event.match_id.value(), cross_type,
                       context.exchange_timestamp.value());
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::BrokenTradeEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        MatchState* match = matches_.find(event.match_id.value());
        if (match == nullptr) return quarantine(ErrorCode::UnknownMatch);
        if (match->broken) return quarantine(ErrorCode::DuplicateBrokenTrade);
        if (match->printable && match->quantity > cumulative_volume_[match->stock_id]) {
            return quarantine(ErrorCode::InvariantViolation);
        }
        if (match->printable) {
            cumulative_volume_[match->stock_id] -= match->quantity;
        }
        match->broken = true;
        match->broken_feed_sequence = context.feed_sequence.value();
        if (match->printable && last_trade_price_[match->stock_id] == match->price) {
            recompute_last_trade_price(match->stock_id);
        }
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::ImbalanceEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!known_instrument(event.instrument_id)) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        if (!valid_price(event.far_price, id) || !valid_price(event.near_price, id) ||
            !valid_price(event.current_reference_price, id) ||
            event.cross_type == lob::domain::CrossType::Unknown) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        auxiliary_state_[id].imbalance =
            StampedState<lob::domain::ImbalanceEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::ReferencePriceEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!known_instrument(event.instrument_id)) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        const std::size_t kind = static_cast<std::size_t>(event.kind);
        if (kind >= reference_price_kind_count || !valid_price(event.price, id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        auxiliary_state_[id].reference_prices[kind] =
            StampedState<lob::domain::ReferencePriceEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::RegulatoryStatusEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        const std::size_t kind = static_cast<std::size_t>(event.kind);
        if (kind >= regulatory_status_kind_count) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        if (event.instrument_id) {
            if (!known_instrument(*event.instrument_id)) {
                return quarantine(ErrorCode::UnknownInstrument);
            }
            const uint16_t id = static_cast<uint16_t>(event.instrument_id->value());
            auxiliary_state_[id].regulatory_status[kind] =
                StampedState<lob::domain::RegulatoryStatusEvent>{context, event};
        } else {
            market_auxiliary_state_.regulatory_status[kind] =
                StampedState<lob::domain::RegulatoryStatusEvent>{context, event};
        }
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(
        const lob::domain::CircuitBreakerThresholdEvent& event,
        const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!valid_auxiliary_price(event.level_one, 8) ||
            !valid_auxiliary_price(event.level_two, 8) ||
            !valid_auxiliary_price(event.level_three, 8)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        market_auxiliary_state_.circuit_breaker_thresholds =
            StampedState<lob::domain::CircuitBreakerThresholdEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(
        const lob::domain::MarketParticipantPositionEvent& event,
        const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!known_instrument(event.instrument_id) ||
            event.participant.view().empty() || event.participant.size() > 8) {
            return quarantine(known_instrument(event.instrument_id)
                ? ErrorCode::InvalidFieldValue : ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        const auto result = participant_positions_.upsert(
            participant_position_key(id, event.participant.view()),
            ParticipantPositionState{context, event});
        if (result == ParticipantPositionMap::UpsertResult::Full) {
            const StateValidity before = validity_;
            validity_ = StateValidity::Quarantined;
            return TransitionResult::capacity_exhausted(before);
        }
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::IpoQuotingPeriodEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!known_instrument(event.instrument_id)) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        if (event.release_seconds_since_midnight >= 86'400 ||
            !valid_price(event.ipo_price, id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        auxiliary_state_[id].ipo_quoting =
            StampedState<lob::domain::IpoQuotingPeriodEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::AuctionCollarEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!known_instrument(event.instrument_id)) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        if (!valid_price(event.reference_price, id) ||
            !valid_price(event.upper_price, id) ||
            !valid_price(event.lower_price, id)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        auxiliary_state_[id].auction_collar =
            StampedState<lob::domain::AuctionCollarEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::OperationalHaltEvent& event,
                                   const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!known_instrument(event.instrument_id)) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const auto market = operational_market_index(event.market_code.view());
        if (!market) return quarantine(ErrorCode::InvalidFieldValue);
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        auxiliary_state_[id].operational_halts[*market] =
            StampedState<lob::domain::OperationalHaltEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(
        const lob::domain::DirectListingPriceDiscoveryEvent& event,
        const lob::domain::SourceContext& context) noexcept {
        if (!can_mutate()) return blocked_result();
        if (!known_instrument(event.instrument_id)) {
            return quarantine(ErrorCode::UnknownInstrument);
        }
        const uint16_t id = static_cast<uint16_t>(event.instrument_id.value());
        if (!valid_price(event.minimum_allowable_price, id) ||
            !valid_price(event.maximum_allowable_price, id) ||
            !valid_price(event.near_execution_price, id) ||
            !valid_price(event.lower_price_range_collar, id) ||
            !valid_price(event.upper_price_range_collar, id) ||
            event.near_execution_time.value() >= UINT64_C(86400000000000)) {
            return quarantine(ErrorCode::InvalidFieldValue);
        }
        auxiliary_state_[id].direct_listing =
            StampedState<lob::domain::DirectListingPriceDiscoveryEvent>{context, event};
        return TransitionResult::applied(validity_);
    }

    TransitionResult apply_payload(const lob::domain::SessionEvent& event,
                                   const lob::domain::SourceContext&) noexcept {
        if (validity_ == StateValidity::Quarantined) return blocked_result();
        if (event.code == lob::domain::SessionEventCode::EndOfMessages) {
            validity_ = StateValidity::Closed;
        } else if (event.code ==
                       lob::domain::SessionEventCode::StartOfMarketHours &&
                   validity_ == StateValidity::Initializing) {
            validity_ = StateValidity::Valid;
        }
        return TransitionResult::applied(validity_);
    }

    template <typename Payload>
    TransitionResult apply_payload(const Payload&,
                                   const lob::domain::SourceContext&) noexcept {
        return TransitionResult::ignored(validity_);
    }

    // Centralized helper to completely destroy an order and reclaim its memory
    void remove_and_recycle(Order* o) {
        // O(1) array indexing completely bypasses std::string construction & hashing overhead
        books[o->stock_id].remove_order(o);

        // Remove the order reference from the O(1) global lookup map
        (void)order_map.remove(o->order_id);

        // Return the order object to the memory pool's free list in O(1)
        pool.deallocate(o);
    }
    // Shared insertion path for new orders and replacements. Does not emit
    // publication events; callers define the correct external event semantics.
    inline bool insert_order_for_stock(uint64_t order_id, char side, uint32_t shares,
                                       uint16_t stock_id, uint32_t price,
                                       std::string_view participant = {}) noexcept {

        // Allocate from the fixed-size order pool.
        Order* o = pool.allocate();

        o->order_id = order_id;
        o->side = side;
        o->shares = shares;
        o->price = price;
        o->participant.fill(0);
        if (!participant.empty()) {
            std::memcpy(o->participant.data(), participant.data(),
                        std::min(participant.size(), o->participant.size()));
        }

        // Store compact instrument identifier.
        o->stock_id = stock_id;
        // Register order for O(1) identifier lookup.
        if (!order_map.add(order_id, o)) {
            pool.deallocate(o);
            return false;
        }

        // Insert into the instrument-local book.
        books[stock_id].add_order(o);

        return true;
    }

    // Serialize and enqueue a publication event without allocation or locking
    // The queue is deliberately non-blocking; if it is full, the book itself remains internally correct but the external event stream is incomplete
    // The compromised flag is sticky and must trigger a snapshot/recovery
    inline void publish_event(BookEventType type, uint16_t stock_id, char side, char trading_state,
                               uint64_t shares, uint32_t price, uint64_t order_id, uint64_t order_id2,
                               uint64_t exchange_timestamp, const char* stock_ptr) noexcept {
        METHOD_TRACE("LobEngine::publish_event");
        core::ScopedLatencyTimer timer(core::LatencyStage::PUBLISH);
        if (publication_channel_ == nullptr ||
            validity_ != lob::domain::StateValidity::Valid) [[unlikely]] {
            return;
        }
        BookEvent ev{};
        ev.exchange_timestamp = exchange_timestamp;
        ev.order_id = order_id;
        ev.order_id2 = order_id2;
        ev.shares = shares;
        ev.price = price;
        ev.stock_id = stock_id;
        ev.type = type;
        ev.side = side;
        ev.trading_state = trading_state;
        if (stock_ptr) {
            std::memcpy(ev.stock, stock_ptr, sizeof(ev.stock));
        }

        if (staged_publications_ != nullptr) {
            if (staged_publication_count_ < staged_publication_capacity_) {
                staged_publications_[staged_publication_count_++] = ev;
            } else {
                staged_publication_overflow_ = true;
            }
            return;
        }
        (void)publication_channel_->try_publish(ev);
    }

    // Preallocated order storage to avoid runtime allocation overhead.
    OrderPool pool;

    // Flat lookup structure mapping order identifiers to order objects.
    OrderMap order_map;

    // Null in isolated engines and during startup replay.
    core::PublicationChannel* publication_channel_;
    BookEvent* staged_publications_ = nullptr;
    std::size_t staged_publication_capacity_ = 0;
    std::size_t staged_publication_count_ = 0;
    bool staged_publication_overflow_ = false;
    bool commit_apply_active_ = false;

    // Contiguous collection of instrument order books.
    std::array<PriceBook, MAX_TICKERS> books;

    // Dense ticker identifier cache for low-latency symbol resolution.
    std::array<uint64_t, MAX_TICKERS> ticker_cache{};

    std::array<bool, MAX_TICKERS> instrument_known_{};
    std::array<lob::domain::Price::Scale, MAX_TICKERS> price_scale_{};
    std::array<uint64_t, MAX_TICKERS> round_lot_size_{};

    // Exchange trading status indexed by internal instrument identifier.
    std::array<char, MAX_TICKERS> trading_state_{};

    // Separate tape state to keep book mutation paths cache-local.
    std::array<uint32_t, MAX_TICKERS> last_trade_price_{};
    std::array<uint64_t, MAX_TICKERS> cumulative_volume_{};

    // Off-hot-path authoritative state for Nasdaq administration and auction
    // messages. One startup allocation avoids inflating every engine stack.
    std::vector<InstrumentAuxiliaryState> auxiliary_state_;
    MarketAuxiliaryState market_auxiliary_state_{};
    ParticipantPositionMap participant_positions_;
    MatchMap matches_;

    // Monotonically assigned dense instrument identifier.
    uint16_t next_stock_id;
    StateValidity validity_ = StateValidity::Initializing;
};

#endif
