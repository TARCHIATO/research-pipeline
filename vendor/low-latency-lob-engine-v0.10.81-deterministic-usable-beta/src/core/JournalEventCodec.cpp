#include "core/JournalEventCodec.h"

#include <cstddef>
#include <type_traits>
#include <utility>

#include "core/SnapshotEventCodec.h"

namespace core::journal {
namespace {

using namespace lob::domain;
using portable::BinaryReader;
using portable::BinaryWriter;
using portable::DecodeError;

static_assert(static_cast<std::uint8_t>(JournalEventKind::InstrumentDirectory) ==
              static_cast<std::uint8_t>(
                  snapshot::PersistedEventKind::InstrumentDirectory));
static_assert(static_cast<std::uint8_t>(JournalEventKind::TradingStatus) ==
              static_cast<std::uint8_t>(snapshot::PersistedEventKind::TradingStatus));
static_assert(static_cast<std::uint8_t>(JournalEventKind::RegulatoryStatus) ==
              static_cast<std::uint8_t>(snapshot::PersistedEventKind::RegulatoryStatus));
static_assert(static_cast<std::uint8_t>(JournalEventKind::Imbalance) ==
              static_cast<std::uint8_t>(snapshot::PersistedEventKind::Imbalance));
static_assert(static_cast<std::uint8_t>(JournalEventKind::ReferencePrice) ==
              static_cast<std::uint8_t>(snapshot::PersistedEventKind::ReferencePrice));
static_assert(static_cast<std::uint8_t>(JournalEventKind::MarketParticipantPosition) ==
              static_cast<std::uint8_t>(
                  snapshot::PersistedEventKind::MarketParticipantPosition));
static_assert(static_cast<std::uint8_t>(JournalEventKind::CircuitBreakerThreshold) ==
              static_cast<std::uint8_t>(
                  snapshot::PersistedEventKind::CircuitBreakerThreshold));
static_assert(static_cast<std::uint8_t>(JournalEventKind::IpoQuotingPeriod) ==
              static_cast<std::uint8_t>(snapshot::PersistedEventKind::IpoQuotingPeriod));
static_assert(static_cast<std::uint8_t>(JournalEventKind::AuctionCollar) ==
              static_cast<std::uint8_t>(snapshot::PersistedEventKind::AuctionCollar));
static_assert(static_cast<std::uint8_t>(JournalEventKind::OperationalHalt) ==
              static_cast<std::uint8_t>(snapshot::PersistedEventKind::OperationalHalt));
static_assert(static_cast<std::uint8_t>(
                  JournalEventKind::DirectListingPriceDiscovery) ==
              static_cast<std::uint8_t>(
                  snapshot::PersistedEventKind::DirectListingPriceDiscovery));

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

bool write_price(BinaryWriter& writer, Price value) {
    if (value.mantissa() < 0) return false;
    writer.price(value);
    return true;
}

bool read_price(BinaryReader& reader, Price& value) noexcept {
    return reader.price(value) && value.mantissa() >= 0;
}

void write_optional_bool(BinaryWriter& writer,
                         const std::optional<bool>& value) {
    writer.boolean(value.has_value());
    if (value) writer.boolean(*value);
}

bool read_optional_bool(BinaryReader& reader,
                        std::optional<bool>& value) noexcept {
    bool present = false;
    if (!reader.boolean(present)) return false;
    if (!present) {
        value.reset();
        return true;
    }
    bool decoded = false;
    if (!reader.boolean(decoded)) return false;
    value = decoded;
    return true;
}

DecodeError failure(const BinaryReader& reader) noexcept {
    return reader.error() == DecodeError::None ? DecodeError::InvalidRecord
                                                : reader.error();
}

template <typename Payload>
EventDecodeResult decoded(SourceContext context, Payload payload) {
    return {NormalizedEvent{context, EventPayload{payload}}, DecodeError::None};
}

template <typename Payload>
constexpr std::optional<JournalEventKind> journal_only_kind() noexcept {
    if constexpr (std::is_same_v<Payload, SessionEvent>)
        return JournalEventKind::Session;
    else if constexpr (std::is_same_v<Payload, AddOrderEvent>)
        return JournalEventKind::AddOrder;
    else if constexpr (std::is_same_v<Payload, ExecuteOrderEvent>)
        return JournalEventKind::ExecuteOrder;
    else if constexpr (std::is_same_v<Payload, CancelOrderEvent>)
        return JournalEventKind::CancelOrder;
    else if constexpr (std::is_same_v<Payload, DeleteOrderEvent>)
        return JournalEventKind::DeleteOrder;
    else if constexpr (std::is_same_v<Payload, ReplaceOrderEvent>)
        return JournalEventKind::ReplaceOrder;
    else if constexpr (std::is_same_v<Payload, TradeEvent>)
        return JournalEventKind::Trade;
    else if constexpr (std::is_same_v<Payload, CrossTradeEvent>)
        return JournalEventKind::CrossTrade;
    else if constexpr (std::is_same_v<Payload, BrokenTradeEvent>)
        return JournalEventKind::BrokenTrade;
    else if constexpr (std::is_same_v<Payload, AdapterExtensionEvent>)
        return JournalEventKind::AdapterExtension;
    else
        return std::nullopt;
}

bool encode_payload(const SessionEvent& value, BinaryWriter& writer) {
    return write_enum(writer, value.code, SessionEventCode::EndOfMessages);
}

bool encode_payload(const AddOrderEvent& value, BinaryWriter& writer) {
    writer.strong(value.instrument_id);
    writer.strong(value.order_id);
    if (!write_enum(writer, value.side, Side::Sell)) return false;
    writer.strong(value.quantity);
    if (!write_price(writer, value.price)) return false;
    writer.boolean(value.participant.has_value());
    if (value.participant) writer.text(*value.participant);
    return true;
}

bool encode_payload(const ExecuteOrderEvent& value, BinaryWriter& writer) {
    writer.strong(value.order_id);
    writer.strong(value.quantity);
    writer.strong(value.match_id);
    writer.boolean(value.execution_price.has_value());
    if (value.execution_price && !write_price(writer, *value.execution_price)) {
        return false;
    }
    write_optional_bool(writer, value.printable);
    return true;
}

bool encode_payload(const CancelOrderEvent& value, BinaryWriter& writer) {
    writer.strong(value.order_id);
    writer.strong(value.quantity);
    return true;
}

bool encode_payload(const DeleteOrderEvent& value, BinaryWriter& writer) {
    writer.strong(value.order_id);
    return true;
}

bool encode_payload(const ReplaceOrderEvent& value, BinaryWriter& writer) {
    writer.strong(value.original_order_id);
    writer.strong(value.new_order_id);
    writer.strong(value.quantity);
    return write_price(writer, value.price);
}

bool encode_payload(const TradeEvent& value, BinaryWriter& writer) {
    writer.strong(value.instrument_id);
    writer.optional_strong(value.order_id);
    if (!write_enum(writer, value.side, Side::Sell)) return false;
    writer.strong(value.quantity);
    if (!write_price(writer, value.price)) return false;
    writer.strong(value.match_id);
    return true;
}

bool encode_payload(const CrossTradeEvent& value, BinaryWriter& writer) {
    writer.strong(value.instrument_id);
    writer.strong(value.quantity);
    if (!write_price(writer, value.price)) return false;
    writer.strong(value.match_id);
    return value.cross_type != CrossType::Unknown &&
           write_enum(writer, value.cross_type, CrossType::Extended);
}

bool encode_payload(const BrokenTradeEvent& value, BinaryWriter& writer) {
    writer.strong(value.match_id);
    return true;
}

bool encode_payload(const AdapterExtensionEvent& value, BinaryWriter& writer) {
    if (value.payload_size > value.payload.size()) return false;
    writer.u16(value.type_code);
    writer.u8(value.payload_size);
    for (std::size_t index = 0; index < value.payload_size; ++index) {
        writer.u8(std::to_integer<std::uint8_t>(value.payload[index]));
    }
    return true;
}

}  // namespace

bool JournalEventCodec::encode(const NormalizedEvent& event,
                               BinaryWriter& writer) {
    if (snapshot::SnapshotEventCodec::encode(event, writer)) return true;
    return std::visit([&](const auto& payload) {
        using Payload = std::decay_t<decltype(payload)>;
        constexpr auto kind = journal_only_kind<Payload>();
        if constexpr (!kind) {
            return false;
        } else {
            writer.u8(static_cast<std::uint8_t>(*kind));
            writer.source_context(event.context);
            return encode_payload(payload, writer);
        }
    }, event.payload);
}

EventDecodeResult JournalEventCodec::decode(BinaryReader& reader) noexcept {
    BinaryReader probe = reader;
    std::uint8_t encoded_kind = 0;
    if (!probe.u8(encoded_kind)) return {std::nullopt, failure(probe)};
    if (encoded_kind >= static_cast<std::uint8_t>(JournalEventKind::InstrumentDirectory) &&
        encoded_kind <= static_cast<std::uint8_t>(
                            JournalEventKind::DirectListingPriceDiscovery)) {
        auto result = snapshot::SnapshotEventCodec::decode(reader);
        return {std::move(result.event), result.error};
    }
    if (encoded_kind < static_cast<std::uint8_t>(JournalEventKind::Session) ||
        encoded_kind > static_cast<std::uint8_t>(
                           JournalEventKind::AdapterExtension)) {
        return {std::nullopt, DecodeError::UnsupportedRecord};
    }

    SourceContext context{};
    if (!reader.u8(encoded_kind) || !reader.source_context(context)) {
        return {std::nullopt, failure(reader)};
    }
    switch (static_cast<JournalEventKind>(encoded_kind)) {
    case JournalEventKind::Session: {
        SessionEvent value{};
        if (!read_enum(reader, value.code, SessionEventCode::EndOfMessages))
            return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case JournalEventKind::AddOrder: {
        AddOrderEvent value{};
        bool participant = false;
        if (!reader.strong(value.instrument_id) || !reader.strong(value.order_id) ||
            !read_enum(reader, value.side, Side::Sell) ||
            !reader.strong(value.quantity) || !read_price(reader, value.price) ||
            !reader.boolean(participant)) return {std::nullopt, failure(reader)};
        if (participant) {
            ParticipantCode decoded_participant;
            if (!reader.text(decoded_participant)) return {std::nullopt, failure(reader)};
            value.participant = decoded_participant;
        }
        return decoded(context, value);
    }
    case JournalEventKind::ExecuteOrder: {
        ExecuteOrderEvent value{};
        bool price_present = false;
        if (!reader.strong(value.order_id) || !reader.strong(value.quantity) ||
            !reader.strong(value.match_id) || !reader.boolean(price_present))
            return {std::nullopt, failure(reader)};
        if (price_present) {
            Price price;
            if (!read_price(reader, price)) return {std::nullopt, failure(reader)};
            value.execution_price = price;
        }
        if (!read_optional_bool(reader, value.printable))
            return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case JournalEventKind::CancelOrder: {
        CancelOrderEvent value{};
        if (!reader.strong(value.order_id) || !reader.strong(value.quantity))
            return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case JournalEventKind::DeleteOrder: {
        DeleteOrderEvent value{};
        if (!reader.strong(value.order_id)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case JournalEventKind::ReplaceOrder: {
        ReplaceOrderEvent value{};
        if (!reader.strong(value.original_order_id) ||
            !reader.strong(value.new_order_id) || !reader.strong(value.quantity) ||
            !read_price(reader, value.price)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case JournalEventKind::Trade: {
        TradeEvent value{};
        if (!reader.strong(value.instrument_id) ||
            !reader.optional_strong(value.order_id) ||
            !read_enum(reader, value.side, Side::Sell) ||
            !reader.strong(value.quantity) || !read_price(reader, value.price) ||
            !reader.strong(value.match_id)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case JournalEventKind::CrossTrade: {
        CrossTradeEvent value{};
        if (!reader.strong(value.instrument_id) || !reader.strong(value.quantity) ||
            !read_price(reader, value.price) || !reader.strong(value.match_id) ||
            !read_enum(reader, value.cross_type, CrossType::Extended) ||
            value.cross_type == CrossType::Unknown) {
            return {std::nullopt, failure(reader)};
        }
        return decoded(context, value);
    }
    case JournalEventKind::BrokenTrade: {
        BrokenTradeEvent value{};
        if (!reader.strong(value.match_id)) return {std::nullopt, failure(reader)};
        return decoded(context, value);
    }
    case JournalEventKind::AdapterExtension: {
        AdapterExtensionEvent value{};
        if (!reader.u16(value.type_code) || !reader.u8(value.payload_size) ||
            value.payload_size > value.payload.size()) {
            return {std::nullopt, failure(reader)};
        }
        for (std::size_t index = 0; index < value.payload_size; ++index) {
            std::uint8_t byte = 0;
            if (!reader.u8(byte)) return {std::nullopt, failure(reader)};
            value.payload[index] = static_cast<std::byte>(byte);
        }
        return decoded(context, value);
    }
    default:
        return {std::nullopt, DecodeError::UnsupportedRecord};
    }
}

}  // namespace core::journal
