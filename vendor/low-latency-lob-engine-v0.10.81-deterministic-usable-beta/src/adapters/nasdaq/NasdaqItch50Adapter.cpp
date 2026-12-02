#include "adapters/nasdaq/NasdaqItch50Adapter.h"

#include <cctype>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>

#include "adapters/nasdaq/Itch50Schema.h"
#include "protocol/StockDirectory.h"
#include "wire/BigEndianReader.h"

namespace lob::adapters::nasdaq {
namespace {

namespace domain = lob::domain;
namespace schema = lob::adapters::nasdaq::itch50;
using lob::wire::Bytes;

constexpr std::uint64_t nanoseconds_per_day = 86'400'000'000'000ULL;
constexpr std::uint32_t maximum_nasdaq_price4 = 2'000'000'000U;

[[nodiscard]] bool one_of(char value, std::string_view allowed) noexcept {
    return allowed.find(value) != std::string_view::npos;
}

[[nodiscard]] bool printable_ascii(
    const std::uint8_t* bytes, std::size_t offset, std::size_t width) noexcept {
    for (std::size_t index = 0; index < width; ++index) {
        if (bytes[offset + index] < 0x20 || bytes[offset + index] > 0x7e) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::optional<domain::VenueCode> venue_code(
    Bytes bytes, std::size_t offset, std::size_t width) noexcept {
    const auto field = lob::wire::read_bytes(bytes, offset, width);
    if (!field) return std::nullopt;
    for (const auto byte : *field) {
        if (byte < 0x20 || byte > 0x7e) return std::nullopt;
    }
    return domain::VenueCode::from(std::string_view{
        reinterpret_cast<const char*>(field->data()), field->size()});
}

[[nodiscard]] std::optional<domain::Symbol> symbol(
    Bytes bytes, std::size_t offset) noexcept {
    constexpr std::size_t width = 8;
    const auto field = lob::wire::read_bytes(bytes, offset, width);
    if (!field) return std::nullopt;

    std::size_t size = width;
    while (size != 0 && (*field)[size - 1] == ' ') --size;
    if (size == 0) return std::nullopt;
    for (std::size_t index = 0; index < size; ++index) {
        if ((*field)[index] < 0x21 || (*field)[index] > 0x7e) return std::nullopt;
    }
    for (std::size_t index = size; index < width; ++index) {
        if ((*field)[index] != ' ') return std::nullopt;
    }
    return domain::Symbol::from(std::string_view{
        reinterpret_cast<const char*>(field->data()), size});
}

[[nodiscard]] std::optional<domain::SessionEventCode> session_code(
    char value) noexcept {
    switch (value) {
    case 'O': return domain::SessionEventCode::StartOfMessages;
    case 'S': return domain::SessionEventCode::StartOfSystemHours;
    case 'Q': return domain::SessionEventCode::StartOfMarketHours;
    case 'M': return domain::SessionEventCode::EndOfMarketHours;
    case 'E': return domain::SessionEventCode::EndOfSystemHours;
    case 'C': return domain::SessionEventCode::EndOfMessages;
    default: return std::nullopt;
    }
}

[[nodiscard]] std::optional<domain::TradingStatus> trading_status(
    char value) noexcept {
    switch (value) {
    case 'H': return domain::TradingStatus::Halted;
    case 'P': return domain::TradingStatus::Paused;
    case 'Q': return domain::TradingStatus::QuotationOnly;
    case 'T': return domain::TradingStatus::Trading;
    default: return std::nullopt;
    }
}

[[nodiscard]] std::optional<domain::CrossType> cross_type(
    char value, bool allow_extended) noexcept {
    switch (value) {
    case 'O': return domain::CrossType::Opening;
    case 'C': return domain::CrossType::Closing;
    case 'H': return domain::CrossType::HaltOrIpo;
    case 'A':
        if (allow_extended) return domain::CrossType::Extended;
        [[fallthrough]];
    default: return std::nullopt;
    }
}

[[nodiscard]] std::optional<domain::ImbalanceSide> imbalance_side(
    char value) noexcept {
    switch (value) {
    case 'B': return domain::ImbalanceSide::Buy;
    case 'S': return domain::ImbalanceSide::Sell;
    case 'N': return domain::ImbalanceSide::None;
    case 'O': return domain::ImbalanceSide::InsufficientOrders;
    case 'P': return domain::ImbalanceSide::Paused;
    default: return std::nullopt;
    }
}

[[nodiscard]] std::optional<std::uint32_t> retail_interest(
    char value) noexcept {
    switch (value) {
    case 'N': return 0U;
    case 'B': return 1U;
    case 'S': return 2U;
    case 'A': return 3U;
    default: return std::nullopt;
    }
}

[[nodiscard]] bool symbol_matches(
    const protocol::InstrumentInfo& instrument,
    const std::uint8_t* bytes,
    std::size_t offset) noexcept {
    return std::memcmp(instrument.ticker, bytes + offset, 8) == 0;
}

[[nodiscard]] std::optional<domain::Price> price8(
    Bytes bytes, std::size_t offset) noexcept {
    const auto raw = lob::wire::read_u64(bytes, offset);
    if (!raw || *raw > static_cast<std::uint64_t>(
                           std::numeric_limits<domain::Price::Mantissa>::max())) {
        return std::nullopt;
    }
    return domain::Price::from(static_cast<domain::Price::Mantissa>(*raw), 8);
}

[[nodiscard]] std::optional<domain::Price> price4(
    Bytes bytes, std::size_t offset) noexcept {
    const auto raw = lob::wire::read_u32(bytes, offset);
    return raw && *raw <= maximum_nasdaq_price4
        ? domain::Price::from(*raw, 4)
        : std::nullopt;
}

}  // namespace

domain::ProcessingError NasdaqItch50Adapter::error(
    domain::SourceContext context,
    domain::ErrorCode code,
    domain::ErrorClass classification,
    std::optional<domain::InstrumentId> instrument,
    std::optional<domain::OrderId> order) const {
    const auto after = classification >= domain::ErrorClass::StateThreatening
        ? domain::StateValidity::Quarantined
        : domain::StateValidity::Initializing;
    return {context, code, classification, domain::ErrorScope::Message,
            std::nullopt, instrument, order,
            domain::StateValidity::Initializing, after};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_message(
    const std::uint8_t* data,
    std::uint16_t length,
    domain::SourceContext context) {
    if (data == nullptr || length == 0) {
        return error(context, domain::ErrorCode::InvalidMessageLength,
                     domain::ErrorClass::StateThreatening);
    }

    const auto* definition = schema::find_message(static_cast<char>(data[0]));
    if (definition == nullptr) {
        return error(context, domain::ErrorCode::UnsupportedMessageType,
                     domain::ErrorClass::StateThreatening);
    }
    if (length != definition->length) {
        return error(context, domain::ErrorCode::InvalidMessageLength,
                     domain::ErrorClass::StateThreatening);
    }

    const Bytes bytes{data, length};
    const auto locate = lob::wire::read_u16(
        bytes, schema::CommonHeader::stock_locate_offset);
    const auto tracking = lob::wire::read_u16(
        bytes, schema::CommonHeader::tracking_number_offset);
    const auto timestamp = lob::wire::read_u48(
        bytes, schema::CommonHeader::timestamp_offset);
    if (!locate || !tracking || !timestamp || *timestamp >= nanoseconds_per_day) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }
    context.exchange_timestamp = domain::ExchangeTimestamp{*timestamp};
    context.venue_instrument_id = domain::VenueInstrumentId{*locate};
    context.tracking_number = domain::VenueTrackingNumber{*tracking};

    switch (definition->type) {
    case 'S': return decode_system_event(data, context);
    case 'R': return decode_stock_directory(data, context);
    case 'H': return decode_trading_action(data, context);
    case 'Y': return decode_reg_sho(data, context);
    case 'L': return decode_participant_position(data, context);
    case 'V': return decode_mwcb_levels(data, context);
    case 'W': return decode_mwcb_status(data, context);
    case 'K': return decode_ipo_quoting_period(data, context);
    case 'J': return decode_auction_collar(data, context);
    case 'h': return decode_operational_halt(data, context);
    case 'A': return decode_add_order(data, context, false);
    case 'F': return decode_add_order(data, context, true);
    case 'E': return decode_order_executed(data, context, false);
    case 'C': return decode_order_executed(data, context, true);
    case 'X': return decode_order_cancel(data, context);
    case 'D': return decode_order_delete(data, context);
    case 'U': return decode_order_replace(data, context);
    case 'P': return decode_trade(data, context);
    case 'Q': return decode_cross_trade(data, context);
    case 'B': return decode_broken_trade(data, context);
    case 'I': return decode_imbalance(data, context);
    case 'N': return decode_retail_interest(data, context);
    case 'O': return decode_direct_listing(data, context);
    default:
        return error(context, domain::ErrorCode::UnsupportedMessageType,
                     domain::ErrorClass::StateThreatening);
    }
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_system_event(
    const std::uint8_t* data, domain::SourceContext context) {
    if (context.venue_instrument_id->value() != 0) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }
    const auto code = session_code(static_cast<char>(data[11]));
    if (!code) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }
    return domain::NormalizedEvent{context, domain::SessionEvent{*code}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_stock_directory(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, itch50::find_message('R')->length};
    const auto locate = context.venue_instrument_id->value();
    const auto parsed_symbol = symbol(bytes, 11);
    const auto round_lot = lob::wire::read_u32(bytes, 21);
    const auto market_category = venue_code(bytes, 19, 1);
    const auto financial_status = venue_code(bytes, 20, 1);
    const auto issue_classification = venue_code(bytes, 26, 1);
    const auto issue_subtype = venue_code(bytes, 27, 2);
    const auto authenticity = venue_code(bytes, 29, 1);
    const auto short_sale_threshold = venue_code(bytes, 30, 1);
    const auto ipo_flag = venue_code(bytes, 31, 1);
    const auto luld_tier = venue_code(bytes, 32, 1);
    const auto etp_flag = venue_code(bytes, 33, 1);
    const auto leverage = lob::wire::read_u32(bytes, 34);
    const auto inverse = venue_code(bytes, 38, 1);

    const char market = static_cast<char>(data[19]);
    const char financial = static_cast<char>(data[20]);
    const char round_lots_only = static_cast<char>(data[25]);
    const char classification = static_cast<char>(data[26]);
    const char auth = static_cast<char>(data[29]);
    const char threshold = static_cast<char>(data[30]);
    const char ipo = static_cast<char>(data[31]);
    const char tier = static_cast<char>(data[32]);
    const char etp = static_cast<char>(data[33]);
    const char inverse_value = static_cast<char>(data[38]);

    if (locate == 0 || !parsed_symbol || !round_lot || *round_lot == 0 ||
        !market_category || !financial_status || !issue_classification ||
        !issue_subtype || !authenticity || !short_sale_threshold || !ipo_flag ||
        !luld_tier || !etp_flag || !leverage || !inverse ||
        !one_of(market, "QGSNAPZV ") ||
        !one_of(financial, "DEQSGHJKCN ") ||
        !one_of(round_lots_only, "YN") ||
        !one_of(classification, "ABCFILNOPQRSTU") ||
        !one_of(auth, "PT") || !one_of(threshold, "YN ") ||
        !one_of(ipo, "YN ") || !one_of(tier, "12 ") ||
        !one_of(etp, "YN ") || !one_of(inverse_value, "YN")) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }

    if (const auto* existing = directory_->find(locate)) {
        if (std::memcmp(existing->ticker, data + 11, 8) != 0 ||
            existing->round_lot_size != *round_lot) {
            return error(context, domain::ErrorCode::InvalidFieldValue,
                         domain::ErrorClass::StateThreatening,
                         domain::InstrumentId{existing->internal_instrument_id});
        }
    }

    const auto* registered = directory_->register_instrument(
        locate, reinterpret_cast<const char*>(data + 11), *round_lot, 0);
    if (registered == nullptr) {
        return error(context, domain::ErrorCode::CapacityExhausted,
                     domain::ErrorClass::StateThreatening);
    }

    return domain::NormalizedEvent{context, domain::InstrumentDirectoryEvent{
        domain::InstrumentId{registered->internal_instrument_id},
        domain::VenueInstrumentId{locate}, *parsed_symbol, 4,
        domain::Quantity{*round_lot}, *market_category, *financial_status,
        round_lots_only == 'Y', *issue_classification, *issue_subtype,
        *authenticity, *short_sale_threshold, *ipo_flag, *luld_tier, *etp_flag,
        *leverage, *inverse}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_trading_action(
    const std::uint8_t* data, domain::SourceContext context) {
    const auto locate = context.venue_instrument_id->value();
    const auto* instrument = directory_->find(locate);
    const auto status = trading_status(static_cast<char>(data[19]));
    const auto reason = domain::ReasonCode::from(std::string_view{
        reinterpret_cast<const char*>(data + 21), 4});
    if (instrument == nullptr || !symbol_matches(*instrument, data, 11) ||
        !status || data[20] != ' ' || !reason ||
        !printable_ascii(data, 21, 4)) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(context,
                     instrument ? domain::ErrorCode::InvalidFieldValue
                                : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening,
                     instrument ? std::optional{domain::InstrumentId{
                                      instrument->internal_instrument_id}}
                                : std::nullopt);
    }
    directory_->update_trading_state(locate, static_cast<char>(data[19]));
    return domain::NormalizedEvent{context, domain::TradingStatusEvent{
        domain::InstrumentId{instrument->internal_instrument_id},
        *status, *reason}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_reg_sho(
    const std::uint8_t* data, domain::SourceContext context) {
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const char action = static_cast<char>(data[19]);
    if (instrument == nullptr || !symbol_matches(*instrument, data, 11) ||
        !one_of(action, "012")) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(context,
                     instrument ? domain::ErrorCode::InvalidFieldValue
                                : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening,
                     instrument ? std::optional{domain::InstrumentId{
                                      instrument->internal_instrument_id}}
                                : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::RegulatoryStatusEvent{
        domain::InstrumentId{instrument->internal_instrument_id},
        domain::RegulatoryStatusKind::ShortSaleRestriction,
        static_cast<std::uint32_t>(action - '0')}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_participant_position(
    const std::uint8_t* data, domain::SourceContext context) {
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const auto participant = domain::ParticipantCode::from(std::string_view{
        reinterpret_cast<const char*>(data + 11), 4});
    const auto mode = venue_code(Bytes{data, 26}, 24, 1);
    const auto state = venue_code(Bytes{data, 26}, 25, 1);
    const char primary = static_cast<char>(data[23]);
    if (instrument == nullptr || !symbol_matches(*instrument, data, 15) ||
        !participant || !mode || !state || !printable_ascii(data, 11, 4) ||
        !one_of(primary, "YN") ||
        !one_of(static_cast<char>(data[24]), "NPSRL") ||
        !one_of(static_cast<char>(data[25]), "AEWSD")) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(context,
                     instrument ? domain::ErrorCode::InvalidFieldValue
                                : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening,
                     instrument ? std::optional{domain::InstrumentId{
                                      instrument->internal_instrument_id}}
                                : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::MarketParticipantPositionEvent{
        domain::InstrumentId{instrument->internal_instrument_id}, *participant,
        primary == 'Y' ? domain::PrimaryMarketMaker::Yes
                       : domain::PrimaryMarketMaker::No,
        *mode, *state}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_mwcb_levels(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 35};
    const auto first = price8(bytes, 11);
    const auto second = price8(bytes, 19);
    const auto third = price8(bytes, 27);
    if (context.venue_instrument_id->value() != 0 || !first || !second || !third) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }
    return domain::NormalizedEvent{context, domain::CircuitBreakerThresholdEvent{
        *first, *second, *third}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_mwcb_status(
    const std::uint8_t* data, domain::SourceContext context) {
    const char level = static_cast<char>(data[11]);
    if (context.venue_instrument_id->value() != 0 || !one_of(level, "123")) {
        return error(context, domain::ErrorCode::InvalidFieldValue,
                     domain::ErrorClass::StateThreatening);
    }
    return domain::NormalizedEvent{context, domain::RegulatoryStatusEvent{
        std::nullopt, domain::RegulatoryStatusKind::MarketWideCircuitBreaker,
        static_cast<std::uint32_t>(level - '0')}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_ipo_quoting_period(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 28};
    const auto* instrument = directory_->find_by_ticker(
        reinterpret_cast<const char*>(data + 11));
    const auto release_time = lob::wire::read_u32(bytes, 19);
    const char qualifier = static_cast<char>(data[23]);
    const auto price = price4(bytes, 24);
    if (context.venue_instrument_id->value() != 0 || instrument == nullptr ||
        !release_time || !price || !one_of(qualifier, "AC") ||
        *release_time >= 86'400 ||
        (qualifier == 'A' && (*release_time == 0 || price->mantissa() == 0)) ||
        (qualifier == 'C' && (*release_time != 0 || price->mantissa() != 0))) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(context,
                     instrument ? domain::ErrorCode::InvalidFieldValue
                                : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening,
                     instrument ? std::optional{domain::InstrumentId{
                                      instrument->internal_instrument_id}}
                                : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::IpoQuotingPeriodEvent{
        domain::InstrumentId{instrument->internal_instrument_id}, *release_time,
        qualifier == 'A' ? domain::IpoReleaseQualifier::Anticipated
                         : domain::IpoReleaseQualifier::Canceled,
        *price}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_auction_collar(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 35};
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const auto reference = price4(bytes, 19);
    const auto upper = price4(bytes, 23);
    const auto lower = price4(bytes, 27);
    const auto extension = lob::wire::read_u32(bytes, 31);
    if (instrument == nullptr || !symbol_matches(*instrument, data, 11) ||
        !reference || !upper || !lower || !extension) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(context,
                     instrument ? domain::ErrorCode::InvalidFieldValue
                                : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening,
                     instrument ? std::optional{domain::InstrumentId{
                                      instrument->internal_instrument_id}}
                                : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::AuctionCollarEvent{
        domain::InstrumentId{instrument->internal_instrument_id}, *reference,
        *upper, *lower, *extension}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_operational_halt(
    const std::uint8_t* data, domain::SourceContext context) {
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const auto market = venue_code(Bytes{data, 21}, 19, 1);
    const char action = static_cast<char>(data[20]);
    if (instrument == nullptr || !symbol_matches(*instrument, data, 11) ||
        !market || !one_of(static_cast<char>(data[19]), "QBX") ||
        !one_of(action, "HT")) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(context,
                     instrument ? domain::ErrorCode::InvalidFieldValue
                                : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening,
                     instrument ? std::optional{domain::InstrumentId{
                                      instrument->internal_instrument_id}}
                                : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::OperationalHaltEvent{
        domain::InstrumentId{instrument->internal_instrument_id}, *market,
        action == 'H' ? domain::OperationalStatus::Halted
                      : domain::OperationalStatus::Trading}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_direct_listing(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 48};
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const char eligible = static_cast<char>(data[19]);
    const auto minimum = price4(bytes, 20);
    const auto maximum = price4(bytes, 24);
    const auto near_price = price4(bytes, 28);
    const auto near_time = lob::wire::read_u64(bytes, 32);
    const auto lower = price4(bytes, 40);
    const auto upper = price4(bytes, 44);
    if (instrument == nullptr || !symbol_matches(*instrument, data, 11) ||
        !one_of(eligible, "NY") || !minimum || !maximum || !near_price ||
        !near_time || *near_time >= nanoseconds_per_day || !lower || !upper) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(context,
                     instrument ? domain::ErrorCode::InvalidFieldValue
                                : domain::ErrorCode::UnknownInstrument,
                     domain::ErrorClass::StateThreatening,
                     instrument ? std::optional{domain::InstrumentId{
                                      instrument->internal_instrument_id}}
                                : std::nullopt);
    }
    return domain::NormalizedEvent{context,
        domain::DirectListingPriceDiscoveryEvent{
            domain::InstrumentId{instrument->internal_instrument_id},
            eligible == 'Y', *minimum, *maximum, *near_price,
            domain::ExchangeTimestamp{*near_time}, *lower, *upper}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_add_order(
    const std::uint8_t* data,
    domain::SourceContext context,
    bool attributed) {
    const Bytes bytes{data, attributed ? std::size_t{40} : std::size_t{36}};
    const auto order = lob::wire::read_u64(bytes, 11);
    const auto shares = lob::wire::read_u32(bytes, 20);
    const auto parsed_price = price4(bytes, 32);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const char side = static_cast<char>(data[19]);
    const auto participant = attributed
        ? domain::ParticipantCode::from(std::string_view{
              reinterpret_cast<const char*>(data + 36), 4})
        : std::optional<domain::ParticipantCode>{};

    if (instrument == nullptr || !order || *order == 0 || !shares ||
        *shares == 0 || !parsed_price || !one_of(side, "BS") ||
        !symbol_matches(*instrument, data, 24) ||
        (attributed && (!participant || !printable_ascii(data, 36, 4)))) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt,
            order ? std::optional{domain::OrderId{*order}} : std::nullopt);
    }

    return domain::NormalizedEvent{context, domain::AddOrderEvent{
        domain::InstrumentId{instrument->internal_instrument_id},
        domain::OrderId{*order},
        side == 'B' ? domain::Side::Buy : domain::Side::Sell,
        domain::Quantity{*shares}, *parsed_price, participant}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_order_executed(
    const std::uint8_t* data,
    domain::SourceContext context,
    bool with_price) {
    const Bytes bytes{data, with_price ? std::size_t{36} : std::size_t{31}};
    const auto order = lob::wire::read_u64(bytes, 11);
    const auto shares = lob::wire::read_u32(bytes, 19);
    const auto match = lob::wire::read_u64(bytes, 23);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const auto execution_price = with_price
        ? price4(bytes, 32)
        : std::optional<domain::Price>{};
    const char printable = with_price ? static_cast<char>(data[31]) : '\0';

    if (instrument == nullptr || !order || *order == 0 || !shares ||
        *shares == 0 || !match || *match == 0 ||
        (with_price && (!execution_price || !one_of(printable, "YN")))) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt,
            order ? std::optional{domain::OrderId{*order}} : std::nullopt);
    }

    return domain::NormalizedEvent{context, domain::ExecuteOrderEvent{
        domain::OrderId{*order}, domain::Quantity{*shares},
        domain::MatchId{*match}, execution_price,
        with_price ? std::optional<bool>{printable == 'Y'} : std::nullopt}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_order_cancel(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 23};
    const auto order = lob::wire::read_u64(bytes, 11);
    const auto shares = lob::wire::read_u32(bytes, 19);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    if (instrument == nullptr || !order || *order == 0 || !shares || *shares == 0) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt,
            order ? std::optional{domain::OrderId{*order}} : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::CancelOrderEvent{
        domain::OrderId{*order}, domain::Quantity{*shares}}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_order_delete(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 19};
    const auto order = lob::wire::read_u64(bytes, 11);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    if (instrument == nullptr || !order || *order == 0) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt,
            order ? std::optional{domain::OrderId{*order}} : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::DeleteOrderEvent{
        domain::OrderId{*order}}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_order_replace(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 35};
    const auto original = lob::wire::read_u64(bytes, 11);
    const auto replacement = lob::wire::read_u64(bytes, 19);
    const auto shares = lob::wire::read_u32(bytes, 27);
    const auto parsed_price = price4(bytes, 31);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    if (instrument == nullptr || !original || *original == 0 || !replacement ||
        *replacement == 0 || *replacement == *original || !shares ||
        *shares == 0 || !parsed_price) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt,
            original ? std::optional{domain::OrderId{*original}} : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::ReplaceOrderEvent{
        domain::OrderId{*original}, domain::OrderId{*replacement},
        domain::Quantity{*shares}, *parsed_price}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_trade(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 44};
    const auto order = lob::wire::read_u64(bytes, 11);
    const auto shares = lob::wire::read_u32(bytes, 20);
    const auto parsed_price = price4(bytes, 32);
    const auto match = lob::wire::read_u64(bytes, 36);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const char side = static_cast<char>(data[19]);
    if (instrument == nullptr || !order || *order != 0 || !shares ||
        *shares == 0 || !parsed_price || !match || *match == 0 ||
        !one_of(side, "BS") || !symbol_matches(*instrument, data, 24)) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt,
            order && *order != 0
                ? std::optional{domain::OrderId{*order}}
                : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::TradeEvent{
        domain::InstrumentId{instrument->internal_instrument_id}, std::nullopt,
        side == 'B' ? domain::Side::Buy : domain::Side::Sell,
        domain::Quantity{*shares}, *parsed_price, domain::MatchId{*match}}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_cross_trade(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 40};
    const auto shares = lob::wire::read_u64(bytes, 11);
    const auto parsed_price = price4(bytes, 27);
    const auto match = lob::wire::read_u64(bytes, 31);
    const auto parsed_cross_type = cross_type(static_cast<char>(data[39]), false);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    if (instrument == nullptr || !shares || !parsed_price || !match ||
        *match == 0 || !parsed_cross_type ||
        !symbol_matches(*instrument, data, 19)) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::CrossTradeEvent{
        domain::InstrumentId{instrument->internal_instrument_id},
        domain::Quantity{*shares}, *parsed_price, domain::MatchId{*match},
        *parsed_cross_type}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_broken_trade(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 19};
    const auto match = lob::wire::read_u64(bytes, 11);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    if (instrument == nullptr || !match || *match == 0) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt);
    }
    return domain::NormalizedEvent{
        context, domain::BrokenTradeEvent{domain::MatchId{*match}}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_imbalance(
    const std::uint8_t* data, domain::SourceContext context) {
    const Bytes bytes{data, 50};
    const auto paired = lob::wire::read_u64(bytes, 11);
    const auto imbalance = lob::wire::read_u64(bytes, 19);
    const auto side = imbalance_side(static_cast<char>(data[27]));
    const auto far = price4(bytes, 36);
    const auto near = price4(bytes, 40);
    const auto current = price4(bytes, 44);
    const auto parsed_cross_type = cross_type(static_cast<char>(data[48]), true);
    const auto variation = venue_code(bytes, 49, 1);
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    if (instrument == nullptr || !paired || !imbalance || !side || !far ||
        !near || !current || !parsed_cross_type || !variation ||
        !one_of(static_cast<char>(data[49]), "L123456789ABC ") ||
        !symbol_matches(*instrument, data, 28)) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::ImbalanceEvent{
        domain::InstrumentId{instrument->internal_instrument_id},
        domain::Quantity{*paired}, domain::Quantity{*imbalance}, *side,
        *far, *near, *current, *parsed_cross_type, *variation}};
}

domain::DecodeOutcome NasdaqItch50Adapter::decode_retail_interest(
    const std::uint8_t* data, domain::SourceContext context) {
    const auto* instrument = directory_->find(context.venue_instrument_id->value());
    const auto interest = retail_interest(static_cast<char>(data[19]));
    if (instrument == nullptr || !interest ||
        !symbol_matches(*instrument, data, 11)) {
        if (instrument == nullptr) directory_->note_unknown_instrument_reference();
        return error(
            context,
            instrument ? domain::ErrorCode::InvalidFieldValue
                       : domain::ErrorCode::UnknownInstrument,
            domain::ErrorClass::StateThreatening,
            instrument ? std::optional{domain::InstrumentId{
                             instrument->internal_instrument_id}}
                       : std::nullopt);
    }
    return domain::NormalizedEvent{context, domain::RegulatoryStatusEvent{
        domain::InstrumentId{instrument->internal_instrument_id},
        domain::RegulatoryStatusKind::RetailPriceImprovement, *interest}};
}

}  // namespace lob::adapters::nasdaq
