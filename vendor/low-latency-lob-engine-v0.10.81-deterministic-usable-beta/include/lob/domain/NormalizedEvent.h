#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <variant>

#include "lob/domain/SourceContext.h"

namespace lob::domain {

enum class SessionEventCode : std::uint8_t {
    StartOfMessages,
    StartOfSystemHours,
    StartOfMarketHours,
    EndOfMarketHours,
    EndOfSystemHours,
    EndOfMessages,
};

enum class TradingStatus : std::uint8_t {
    Halted,
    Trading,
    Paused,
    QuotationOnly,
    Unknown,
};

enum class CrossType : std::uint8_t {
    Opening,
    Closing,
    HaltOrIpo,
    Intraday,
    Extended,
    Unknown,
};

enum class ImbalanceSide : std::uint8_t {
    Buy,
    Sell,
    None,
    InsufficientOrders,
    Paused,
};
enum class ReferencePriceKind : std::uint8_t { Far, Near, Current, Collar };
enum class RegulatoryStatusKind : std::uint8_t {
    ShortSaleRestriction,
    MarketWideCircuitBreaker,
    RetailPriceImprovement,
    IpoQuotingPeriod,
    AuctionCollar,
    AdapterDefined,
};
enum class IpoReleaseQualifier : std::uint8_t { Anticipated, Canceled };
enum class OperationalStatus : std::uint8_t { Halted, Trading };
enum class PrimaryMarketMaker : std::uint8_t { No, Yes };

struct SessionEvent final { SessionEventCode code; };

struct InstrumentDirectoryEvent final {
    InstrumentId instrument_id;
    VenueInstrumentId venue_instrument_id;
    Symbol symbol;
    Price::Scale price_scale;
    Quantity round_lot_size;
    VenueCode market_category{};
    VenueCode financial_status{};
    bool round_lots_only{};
    VenueCode issue_classification{};
    VenueCode issue_subtype{};
    VenueCode authenticity{};
    VenueCode short_sale_threshold{};
    VenueCode ipo_flag{};
    VenueCode luld_reference_price_tier{};
    VenueCode etp_flag{};
    std::uint32_t etp_leverage_factor{};
    VenueCode inverse_indicator{};
};

struct TradingStatusEvent final {
    InstrumentId instrument_id;
    TradingStatus status;
    ReasonCode reason;
};

struct AddOrderEvent final {
    InstrumentId instrument_id;
    OrderId order_id;
    Side side;
    Quantity quantity;
    Price price;
    std::optional<ParticipantCode> participant;
};

struct ExecuteOrderEvent final {
    OrderId order_id;
    Quantity quantity;
    MatchId match_id;
    std::optional<Price> execution_price;
    std::optional<bool> printable = std::nullopt;
};

struct CancelOrderEvent final { OrderId order_id; Quantity quantity; };
struct DeleteOrderEvent final { OrderId order_id; };

struct ReplaceOrderEvent final {
    OrderId original_order_id;
    OrderId new_order_id;
    Quantity quantity;
    Price price;
};

struct TradeEvent final {
    InstrumentId instrument_id;
    std::optional<OrderId> order_id;
    Side side;
    Quantity quantity;
    Price price;
    MatchId match_id;
};

struct CrossTradeEvent final {
    InstrumentId instrument_id;
    Quantity quantity;
    Price price;
    MatchId match_id;
    CrossType cross_type;
};

struct BrokenTradeEvent final { MatchId match_id; };

struct ImbalanceEvent final {
    InstrumentId instrument_id;
    Quantity paired_quantity;
    Quantity imbalance_quantity;
    ImbalanceSide side;
    Price far_price;
    Price near_price;
    Price current_reference_price;
    CrossType cross_type;
    VenueCode price_variation_indicator{};
};

struct ReferencePriceEvent final {
    InstrumentId instrument_id;
    ReferencePriceKind kind;
    Price price;
};

struct RegulatoryStatusEvent final {
    std::optional<InstrumentId> instrument_id;
    RegulatoryStatusKind kind;
    // RetailPriceImprovement uses a stable side mask: bit 0 = buy,
    // bit 1 = sell. Other kinds retain their documented numeric domain.
    std::uint32_t value;
};

struct MarketParticipantPositionEvent final {
    InstrumentId instrument_id;
    ParticipantCode participant;
    PrimaryMarketMaker primary_market_maker;
    VenueCode market_maker_mode;
    VenueCode participant_state;
};

struct CircuitBreakerThresholdEvent final {
    Price level_one;
    Price level_two;
    Price level_three;
};

struct IpoQuotingPeriodEvent final {
    InstrumentId instrument_id;
    std::uint32_t release_seconds_since_midnight;
    IpoReleaseQualifier qualifier;
    Price ipo_price;
};

struct AuctionCollarEvent final {
    InstrumentId instrument_id;
    Price reference_price;
    Price upper_price;
    Price lower_price;
    std::uint32_t extension_number;
};

struct OperationalHaltEvent final {
    InstrumentId instrument_id;
    VenueCode market_code;
    OperationalStatus status;
};

struct DirectListingPriceDiscoveryEvent final {
    InstrumentId instrument_id;
    bool open_eligible;
    Price minimum_allowable_price;
    Price maximum_allowable_price;
    Price near_execution_price;
    ExchangeTimestamp near_execution_time;
    Price lower_price_range_collar;
    Price upper_price_range_collar;
};

// Adapter extensions are diagnostic normalized records, not an escape hatch
// for mutating the authoritative book with unknown semantics.
struct AdapterExtensionEvent final {
    std::uint16_t type_code;
    std::uint8_t payload_size;
    std::array<std::byte, 32> payload;
};

enum class EventKind : std::uint8_t {
    Session,
    InstrumentDirectory,
    TradingStatus,
    AddOrder,
    ExecuteOrder,
    CancelOrder,
    DeleteOrder,
    ReplaceOrder,
    Trade,
    CrossTrade,
    BrokenTrade,
    Imbalance,
    ReferencePrice,
    RegulatoryStatus,
    MarketParticipantPosition,
    CircuitBreakerThreshold,
    IpoQuotingPeriod,
    AuctionCollar,
    OperationalHalt,
    DirectListingPriceDiscovery,
    AdapterExtension,
};

using EventPayload = std::variant<
    SessionEvent, InstrumentDirectoryEvent, TradingStatusEvent, AddOrderEvent,
    ExecuteOrderEvent, CancelOrderEvent, DeleteOrderEvent, ReplaceOrderEvent,
    TradeEvent, CrossTradeEvent, BrokenTradeEvent, ImbalanceEvent,
    ReferencePriceEvent, RegulatoryStatusEvent, MarketParticipantPositionEvent,
    CircuitBreakerThresholdEvent, IpoQuotingPeriodEvent, AuctionCollarEvent,
    OperationalHaltEvent, DirectListingPriceDiscoveryEvent,
    AdapterExtensionEvent>;

struct NormalizedEvent final {
    SourceContext context;
    EventPayload payload;

    [[nodiscard]] constexpr EventKind kind() const noexcept {
        return static_cast<EventKind>(payload.index());
    }
};

static_assert(std::variant_size_v<EventPayload> == 21);
static_assert(std::is_trivially_copyable_v<EventPayload>);
static_assert(std::is_trivially_copyable_v<NormalizedEvent>);
static_assert(sizeof(NormalizedEvent) <= 256);

}  // namespace lob::domain
