#include "core/SnapshotEventCodec.h"

#include <type_traits>

namespace core::snapshot {
namespace {

using namespace lob::domain;
using portable::BinaryReader;
using portable::BinaryWriter;
using portable::DecodeError;

template <typename Enum>
bool write_enum(BinaryWriter& writer, Enum value, Enum maximum) {
    if (value > maximum) return false;
    writer.u8(static_cast<std::uint8_t>(value));
    return true;
}

template <typename Enum>
bool read_enum(BinaryReader& reader, Enum& value, Enum maximum) noexcept {
    std::uint8_t encoded = 0;
    if (!reader.u8(encoded) || encoded > static_cast<std::uint8_t>(maximum)) {
        return false;
    }
    value = static_cast<Enum>(encoded);
    return true;
}

bool write_price(BinaryWriter& writer, Price value,
                 std::optional<Price::Scale> required_scale = std::nullopt) {
    if (value.mantissa() < 0 ||
        (required_scale && value.scale() != *required_scale)) return false;
    writer.price(value);
    return true;
}

bool read_price(BinaryReader& reader, Price& value,
                std::optional<Price::Scale> required_scale = std::nullopt) noexcept {
    return reader.price(value) && value.mantissa() >= 0 &&
           (!required_scale || value.scale() == *required_scale);
}

bool valid_operational_market(const VenueCode& market) noexcept {
    return market.view() == "Q" || market.view() == "B" || market.view() == "X";
}

bool encode_payload(const InstrumentDirectoryEvent& value, BinaryWriter& writer) {
    if (value.symbol.view().empty() || value.symbol.size() > 8 ||
        value.price_scale > Price::maximum_scale) return false;
    writer.strong(value.instrument_id);
    writer.strong(value.venue_instrument_id);
    writer.text(value.symbol);
    writer.u8(value.price_scale);
    writer.strong(value.round_lot_size);
    writer.text(value.market_category);
    writer.text(value.financial_status);
    writer.boolean(value.round_lots_only);
    writer.text(value.issue_classification);
    writer.text(value.issue_subtype);
    writer.text(value.authenticity);
    writer.text(value.short_sale_threshold);
    writer.text(value.ipo_flag);
    writer.text(value.luld_reference_price_tier);
    writer.text(value.etp_flag);
    writer.u32(value.etp_leverage_factor);
    writer.text(value.inverse_indicator);
    return true;
}

bool encode_payload(const TradingStatusEvent& value, BinaryWriter& writer) {
    if (value.status == TradingStatus::Unknown) return false;
    writer.strong(value.instrument_id);
    if (!write_enum(writer, value.status, TradingStatus::QuotationOnly)) return false;
    writer.text(value.reason);
    return true;
}

bool encode_payload(const RegulatoryStatusEvent& value, BinaryWriter& writer) {
    writer.optional_strong(value.instrument_id);
    if (!write_enum(writer, value.kind, RegulatoryStatusKind::AdapterDefined)) {
        return false;
    }
    writer.u32(value.value);
    return true;
}

bool encode_payload(const ImbalanceEvent& value, BinaryWriter& writer) {
    writer.strong(value.instrument_id);
    writer.strong(value.paired_quantity);
    writer.strong(value.imbalance_quantity);
    if (!write_enum(writer, value.side, ImbalanceSide::Paused) ||
        !write_price(writer, value.far_price) ||
        !write_price(writer, value.near_price) ||
        !write_price(writer, value.current_reference_price) ||
        value.cross_type == CrossType::Unknown ||
        !write_enum(writer, value.cross_type, CrossType::Extended)) return false;
    writer.text(value.price_variation_indicator);
    return true;
}

bool encode_payload(const ReferencePriceEvent& value, BinaryWriter& writer) {
    writer.strong(value.instrument_id);
    return write_enum(writer, value.kind, ReferencePriceKind::Collar) &&
           write_price(writer, value.price);
}

bool encode_payload(const MarketParticipantPositionEvent& value,
                    BinaryWriter& writer) {
    if (value.participant.view().empty()) return false;
    writer.strong(value.instrument_id);
    writer.text(value.participant);
    if (!write_enum(writer, value.primary_market_maker,
                    PrimaryMarketMaker::Yes)) return false;
    writer.text(value.market_maker_mode);
    writer.text(value.participant_state);
    return true;
}

bool encode_payload(const CircuitBreakerThresholdEvent& value,
                    BinaryWriter& writer) {
    return write_price(writer, value.level_one, 8) &&
           write_price(writer, value.level_two, 8) &&
           write_price(writer, value.level_three, 8);
}

bool encode_payload(const IpoQuotingPeriodEvent& value, BinaryWriter& writer) {
    if (value.release_seconds_since_midnight >= 86'400) return false;
    writer.strong(value.instrument_id);
    writer.u32(value.release_seconds_since_midnight);
    return write_enum(writer, value.qualifier, IpoReleaseQualifier::Canceled) &&
           write_price(writer, value.ipo_price);
}

bool encode_payload(const AuctionCollarEvent& value, BinaryWriter& writer) {
    writer.strong(value.instrument_id);
    if (!write_price(writer, value.reference_price) ||
        !write_price(writer, value.upper_price) ||
        !write_price(writer, value.lower_price)) return false;
    writer.u32(value.extension_number);
    return true;
}

bool encode_payload(const OperationalHaltEvent& value, BinaryWriter& writer) {
    if (!valid_operational_market(value.market_code)) return false;
    writer.strong(value.instrument_id);
    writer.text(value.market_code);
    return write_enum(writer, value.status, OperationalStatus::Trading);
}

bool encode_payload(const DirectListingPriceDiscoveryEvent& value,
                    BinaryWriter& writer) {
    if (value.near_execution_time.value() >= UINT64_C(86400000000000)) return false;
    writer.strong(value.instrument_id);
    writer.boolean(value.open_eligible);
    if (!write_price(writer, value.minimum_allowable_price) ||
        !write_price(writer, value.maximum_allowable_price) ||
        !write_price(writer, value.near_execution_price)) return false;
    writer.strong(value.near_execution_time);
    return write_price(writer, value.lower_price_range_collar) &&
           write_price(writer, value.upper_price_range_collar);
}

template <typename Payload>
constexpr std::optional<PersistedEventKind> persisted_kind() noexcept {
    if constexpr (std::is_same_v<Payload, InstrumentDirectoryEvent>)
        return PersistedEventKind::InstrumentDirectory;
    else if constexpr (std::is_same_v<Payload, TradingStatusEvent>)
        return PersistedEventKind::TradingStatus;
    else if constexpr (std::is_same_v<Payload, RegulatoryStatusEvent>)
        return PersistedEventKind::RegulatoryStatus;
    else if constexpr (std::is_same_v<Payload, ImbalanceEvent>)
        return PersistedEventKind::Imbalance;
    else if constexpr (std::is_same_v<Payload, ReferencePriceEvent>)
        return PersistedEventKind::ReferencePrice;
    else if constexpr (std::is_same_v<Payload, MarketParticipantPositionEvent>)
        return PersistedEventKind::MarketParticipantPosition;
    else if constexpr (std::is_same_v<Payload, CircuitBreakerThresholdEvent>)
        return PersistedEventKind::CircuitBreakerThreshold;
    else if constexpr (std::is_same_v<Payload, IpoQuotingPeriodEvent>)
        return PersistedEventKind::IpoQuotingPeriod;
    else if constexpr (std::is_same_v<Payload, AuctionCollarEvent>)
        return PersistedEventKind::AuctionCollar;
    else if constexpr (std::is_same_v<Payload, OperationalHaltEvent>)
        return PersistedEventKind::OperationalHalt;
    else if constexpr (std::is_same_v<Payload, DirectListingPriceDiscoveryEvent>)
        return PersistedEventKind::DirectListingPriceDiscovery;
    else
        return std::nullopt;
}

template <typename Payload>
EventDecodeResult decoded(SourceContext context, Payload payload) {
    return {NormalizedEvent{context, EventPayload{payload}}, DecodeError::None};
}

DecodeError failure(const BinaryReader& reader) noexcept {
    return reader.error() == DecodeError::None ? DecodeError::InvalidRecord
                                                : reader.error();
}

}  // namespace

bool SnapshotEventCodec::encode(const NormalizedEvent& event,
                                BinaryWriter& writer) {
    return std::visit([&](const auto& payload) {
        using Payload = std::decay_t<decltype(payload)>;
        constexpr auto kind = persisted_kind<Payload>();
        if constexpr (!kind) {
            return false;
        } else {
            writer.u8(static_cast<std::uint8_t>(*kind));
            writer.source_context(event.context);
            return encode_payload(payload, writer);
        }
    }, event.payload);
}

EventDecodeResult SnapshotEventCodec::decode(BinaryReader& reader) noexcept {
    std::uint8_t encoded_kind = 0;
    SourceContext context{};
    if (!reader.u8(encoded_kind) || !reader.source_context(context)) {
        return {std::nullopt, failure(reader)};
    }
    const auto kind = static_cast<PersistedEventKind>(encoded_kind);
    switch (kind) {
    case PersistedEventKind::InstrumentDirectory: {
        InstrumentDirectoryEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !reader.strong(value.venue_instrument_id) || !reader.text(value.symbol) ||
            !reader.u8(value.price_scale) || !reader.strong(value.round_lot_size) ||
            !reader.text(value.market_category) ||
            !reader.text(value.financial_status) ||
            !reader.boolean(value.round_lots_only) ||
            !reader.text(value.issue_classification) ||
            !reader.text(value.issue_subtype) || !reader.text(value.authenticity) ||
            !reader.text(value.short_sale_threshold) || !reader.text(value.ipo_flag) ||
            !reader.text(value.luld_reference_price_tier) ||
            !reader.text(value.etp_flag) || !reader.u32(value.etp_leverage_factor) ||
            !reader.text(value.inverse_indicator) || value.symbol.view().empty() ||
            value.symbol.size() > 8 || value.price_scale > Price::maximum_scale) {
            return {std::nullopt, failure(reader)};
        }
        return decoded(context, value);
    }
    case PersistedEventKind::TradingStatus: {
        TradingStatusEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !read_enum(reader, value.status, TradingStatus::QuotationOnly) ||
            !reader.text(value.reason)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case PersistedEventKind::RegulatoryStatus: {
        RegulatoryStatusEvent value{};
        if (!reader.optional_strong(value.instrument_id) ||
            !read_enum(reader, value.kind, RegulatoryStatusKind::AdapterDefined) ||
            !reader.u32(value.value)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case PersistedEventKind::Imbalance: {
        ImbalanceEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !reader.strong(value.paired_quantity) ||
            !reader.strong(value.imbalance_quantity) ||
            !read_enum(reader, value.side, ImbalanceSide::Paused) ||
            !read_price(reader, value.far_price) ||
            !read_price(reader, value.near_price) ||
            !read_price(reader, value.current_reference_price) ||
            !read_enum(reader, value.cross_type, CrossType::Extended) ||
            !reader.text(value.price_variation_indicator)) {
            return {std::nullopt, failure(reader)};
        }
        return decoded(context, value);
    }
    case PersistedEventKind::ReferencePrice: {
        ReferencePriceEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !read_enum(reader, value.kind, ReferencePriceKind::Collar) ||
            !read_price(reader, value.price)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case PersistedEventKind::MarketParticipantPosition: {
        MarketParticipantPositionEvent value{};
        if (!reader.strong(value.instrument_id) || !reader.text(value.participant) ||
            value.participant.view().empty() ||
            !read_enum(reader, value.primary_market_maker, PrimaryMarketMaker::Yes) ||
            !reader.text(value.market_maker_mode) ||
            !reader.text(value.participant_state)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case PersistedEventKind::CircuitBreakerThreshold: {
        CircuitBreakerThresholdEvent value{};
        if (!read_price(reader, value.level_one, 8) ||
            !read_price(reader, value.level_two, 8) ||
            !read_price(reader, value.level_three, 8)) {
            return {std::nullopt, failure(reader)};
        }
        return decoded(context, value);
    }
    case PersistedEventKind::IpoQuotingPeriod: {
        IpoQuotingPeriodEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !reader.u32(value.release_seconds_since_midnight) ||
            value.release_seconds_since_midnight >= 86'400 ||
            !read_enum(reader, value.qualifier, IpoReleaseQualifier::Canceled) ||
            !read_price(reader, value.ipo_price)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case PersistedEventKind::AuctionCollar: {
        AuctionCollarEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !read_price(reader, value.reference_price) ||
            !read_price(reader, value.upper_price) ||
            !read_price(reader, value.lower_price) ||
            !reader.u32(value.extension_number)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case PersistedEventKind::OperationalHalt: {
        OperationalHaltEvent value{};
        if (!reader.strong(value.instrument_id) || !reader.text(value.market_code) ||
            !valid_operational_market(value.market_code) ||
            !read_enum(reader, value.status, OperationalStatus::Trading)) {
            return {std::nullopt, failure(reader)};
        }
        return decoded(context, value);
    }
    case PersistedEventKind::DirectListingPriceDiscovery: {
        DirectListingPriceDiscoveryEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !reader.boolean(value.open_eligible) ||
            !read_price(reader, value.minimum_allowable_price) ||
            !read_price(reader, value.maximum_allowable_price) ||
            !read_price(reader, value.near_execution_price) ||
            !reader.strong(value.near_execution_time) ||
            value.near_execution_time.value() >= UINT64_C(86400000000000) ||
            !read_price(reader, value.lower_price_range_collar) ||
            !read_price(reader, value.upper_price_range_collar)) {
            return {std::nullopt, failure(reader)};
        }
        return decoded(context, value);
    }
    }
    return {std::nullopt, DecodeError::UnsupportedRecord};
}

}  // namespace core::snapshot
