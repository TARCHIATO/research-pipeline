#include "adapters/legacy/LegacySyntheticItchAdapter.h"

#include "core/LatencyProfiler.h"
#include "core/MethodTrace.h"
#include "protocol/StockDirectory.h"
#include "utils/Endian.h"

#include <string_view>

namespace domain = lob::domain;
using lob::adapters::legacy::LegacySyntheticItchAdapter;

namespace {

template <typename Message>
const Message& wire(const uint8_t* data) noexcept {
    return *reinterpret_cast<const Message*>(data);
}

domain::Side decode_side(char side, bool& valid) noexcept {
    valid = side == 'B' || side == 'S';
    return side == 'B' ? domain::Side::Buy : domain::Side::Sell;
}

domain::TradingStatus decode_trading_status(char status) noexcept {
    switch (status) {
    case 'H': return domain::TradingStatus::Halted;
    case 'T': return domain::TradingStatus::Trading;
    case 'P': return domain::TradingStatus::Paused;
    case 'Q': return domain::TradingStatus::QuotationOnly;
    default: return domain::TradingStatus::Unknown;
    }
}

domain::CrossType decode_cross_type(char type) noexcept {
    switch (type) {
    case 'O': return domain::CrossType::Opening;
    case 'C': return domain::CrossType::Closing;
    case 'H': return domain::CrossType::HaltOrIpo;
    case 'I': return domain::CrossType::Intraday;
    case 'E': return domain::CrossType::Extended;
    default: return domain::CrossType::Unknown;
    }
}

}  // namespace

domain::ProcessingError LegacySyntheticItchAdapter::error(
    domain::SourceContext context, domain::ErrorCode code,
    domain::ErrorClass classification,
    std::optional<domain::InstrumentId> instrument,
    std::optional<domain::OrderId> order) const {
    const auto after = classification >= domain::ErrorClass::StateThreatening
        ? domain::StateValidity::Quarantined : domain::StateValidity::Initializing;
    return {context, code, classification, domain::ErrorScope::Message,
            std::nullopt, instrument, order, domain::StateValidity::Initializing, after};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_message(
    const uint8_t* data, uint32_t length, domain::SourceContext context) {
    METHOD_TRACE("LegacySyntheticItchAdapter::decode_message");
    core::ScopedLatencyTimer timer(core::LatencyStage::DECODE);
    if (data == nullptr || length == 0) [[unlikely]] {
        return error(context, domain::ErrorCode::InvalidMessageLength,
                     domain::ErrorClass::StateThreatening);
    }

#define DECODE_CASE(TYPE, MESSAGE, FUNCTION) \
    case TYPE: \
        if (length != sizeof(MESSAGE)) \
            return error(context, domain::ErrorCode::InvalidMessageLength, \
                         domain::ErrorClass::StateThreatening); \
        return FUNCTION(data, context)

    switch (static_cast<char>(data[0])) {
    DECODE_CASE('R', StockDirectoryMsg, decode_stock_directory);
    DECODE_CASE('H', TradingActionMsg, decode_trading_action);
    case 'A':
        if (length != sizeof(AddOrderMsg))
            return error(context, domain::ErrorCode::InvalidMessageLength,
                         domain::ErrorClass::StateThreatening);
        return decode_add_order(data, context, false);
    case 'F':
        if (length != sizeof(AddOrderMPIDMsg))
            return error(context, domain::ErrorCode::InvalidMessageLength,
                         domain::ErrorClass::StateThreatening);
        return decode_add_order(data, context, true);
    DECODE_CASE('E', OrderExecutedMsg, decode_order_executed);
    DECODE_CASE('X', OrderCancelMsg, decode_order_cancel);
    DECODE_CASE('D', OrderDeleteMsg, decode_order_delete);
    DECODE_CASE('U', OrderReplaceMsg, decode_order_replace);
    DECODE_CASE('P', TradeMsg, decode_trade);
    DECODE_CASE('Q', CrossTradeMsg, decode_cross_trade);
    default:
        return error(context, domain::ErrorCode::UnsupportedMessageType,
                     domain::ErrorClass::ExpectedCondition);
    }
#undef DECODE_CASE
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_packet(
    const uint8_t* payload, uint32_t length, domain::SourceContext context) {
    if (payload == nullptr || length <= NETWORK_HEADER_SIZE) {
        return error(context, domain::ErrorCode::InvalidMessageLength,
                     domain::ErrorClass::RejectedStatePreserved);
    }
    return decode_message(payload + NETWORK_HEADER_SIZE,
                          length - NETWORK_HEADER_SIZE, context);
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_stock_directory(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<StockDirectoryMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    const uint32_t locate = bswap_32(message.stock_locate);
    const uint32_t round_lot = bswap_32(message.round_lot_size);
    if (round_lot == 0) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }
    const auto* info = directory_->register_instrument(
        locate, message.stock, round_lot, message.trading_state);
    const auto symbol = domain::Symbol::from(std::string_view{message.stock, 8});
    if (info == nullptr || !symbol) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }
    return domain::NormalizedEvent{context, domain::InstrumentDirectoryEvent{
        domain::InstrumentId{info->internal_instrument_id},
        domain::VenueInstrumentId{locate}, *symbol, 4, domain::Quantity{round_lot}}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_trading_action(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<TradingActionMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    const uint32_t locate = bswap_32(message.stock_locate);
    const auto* info = directory_->find(locate);
    const auto status = decode_trading_status(message.trading_state);
    if (info == nullptr) {
        directory_->note_unknown_instrument_reference();
        return error(context, domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening);
    }
    if (status == domain::TradingStatus::Unknown) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening,
                     domain::InstrumentId{info->internal_instrument_id});
    }
    directory_->update_trading_state(locate, message.trading_state);
    return domain::NormalizedEvent{context, domain::TradingStatusEvent{
        domain::InstrumentId{info->internal_instrument_id}, status,
        *domain::ReasonCode::from(std::string_view{message.reason, 4})}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_add_order(
    const uint8_t* data, domain::SourceContext context, bool attributed) {
    const AddOrderMsg* message = reinterpret_cast<const AddOrderMsg*>(data);
    const AddOrderMPIDMsg* mpid = reinterpret_cast<const AddOrderMPIDMsg*>(data);
    const uint32_t locate = bswap_32(message->stock_locate);
    const auto* info = directory_->find(locate);
    const domain::OrderId order{bswap_64(message->order_id)};
    if (info == nullptr) {
        directory_->note_unknown_instrument_reference();
        return error(context, domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening, std::nullopt, order);
    }
    bool side_valid = false;
    const auto side = decode_side(message->buy_sell_indicator, side_valid);
    const uint32_t shares = bswap_32(message->shares);
    const uint32_t raw_price = bswap_32(message->price);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message->timestamp)};
    const auto price = domain::Price::from(raw_price, 4);
    if (!side_valid || shares == 0 || !price) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening,
                     domain::InstrumentId{info->internal_instrument_id}, order);
    }
    std::optional<domain::ParticipantCode> participant;
    if (attributed) participant = domain::ParticipantCode::from(
        std::string_view{mpid->attribution, 4});
    return domain::NormalizedEvent{context, domain::AddOrderEvent{
        domain::InstrumentId{info->internal_instrument_id}, order, side,
        domain::Quantity{shares}, *price, participant}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_order_executed(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<OrderExecutedMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    const uint32_t shares = bswap_32(message.executed_shares);
    if (shares == 0) return error(context, domain::ErrorCode::InvalidFieldValue,
                                  domain::ErrorClass::StateThreatening);
    return domain::NormalizedEvent{context, domain::ExecuteOrderEvent{
        domain::OrderId{bswap_64(message.order_id)}, domain::Quantity{shares},
        domain::MatchId{bswap_64(message.match_number)}, std::nullopt}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_order_cancel(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<OrderCancelMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    const uint32_t shares = bswap_32(message.canceled_shares);
    if (shares == 0) return error(context, domain::ErrorCode::InvalidFieldValue,
                                  domain::ErrorClass::StateThreatening);
    return domain::NormalizedEvent{context, domain::CancelOrderEvent{
        domain::OrderId{bswap_64(message.order_id)}, domain::Quantity{shares}}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_order_delete(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<OrderDeleteMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    return domain::NormalizedEvent{context, domain::DeleteOrderEvent{
        domain::OrderId{bswap_64(message.order_id)}}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_order_replace(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<OrderReplaceMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    const uint32_t shares = bswap_32(message.shares);
    const auto price = domain::Price::from(bswap_32(message.price), 4);
    if (shares == 0 || !price) return error(context, domain::ErrorCode::InvalidFieldValue,
                                            domain::ErrorClass::StateThreatening);
    return domain::NormalizedEvent{context, domain::ReplaceOrderEvent{
        domain::OrderId{bswap_64(message.original_order_id)},
        domain::OrderId{bswap_64(message.new_order_id)}, domain::Quantity{shares}, *price}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_trade(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<TradeMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    const uint32_t locate = bswap_32(message.stock_locate);
    const auto* info = directory_->find(locate);
    bool side_valid = false;
    const auto side = decode_side(message.buy_sell_indicator, side_valid);
    const uint32_t shares = bswap_32(message.shares);
    const auto price = domain::Price::from(bswap_32(message.price), 4);
    if (info == nullptr || !side_valid || shares == 0 || !price) {
        if (info == nullptr) directory_->note_unknown_instrument_reference();
        return error(context, info ? domain::ErrorCode::InvalidFieldValue
                                   : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening);
    }
    return domain::NormalizedEvent{context, domain::TradeEvent{
        domain::InstrumentId{info->internal_instrument_id},
        domain::OrderId{bswap_64(message.order_id)}, side, domain::Quantity{shares},
        *price, domain::MatchId{bswap_64(message.match_number)}}};
}

domain::DecodeOutcome LegacySyntheticItchAdapter::decode_cross_trade(
    const uint8_t* data, domain::SourceContext context) {
    const auto& message = wire<CrossTradeMsg>(data);
    context.exchange_timestamp = domain::ExchangeTimestamp{bswap_64(message.timestamp)};
    const uint32_t locate = bswap_32(message.stock_locate);
    const auto* info = directory_->find(locate);
    const uint64_t shares = bswap_64(message.shares);
    const auto price = domain::Price::from(bswap_32(message.cross_price), 4);
    const auto cross_type = decode_cross_type(message.cross_type);
    if (info == nullptr || shares == 0 || !price || cross_type == domain::CrossType::Unknown) {
        if (info == nullptr) directory_->note_unknown_instrument_reference();
        return error(context, info ? domain::ErrorCode::InvalidFieldValue
                                   : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening);
    }
    return domain::NormalizedEvent{context, domain::CrossTradeEvent{
        domain::InstrumentId{info->internal_instrument_id}, domain::Quantity{shares},
        *price, domain::MatchId{bswap_64(message.match_number)}, cross_type}};
}
