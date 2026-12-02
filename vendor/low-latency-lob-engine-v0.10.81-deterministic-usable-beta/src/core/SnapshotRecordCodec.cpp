#include "core/SnapshotRecordCodec.h"
#include "core/SnapshotEventCodec.h"

#include <array>
#include <type_traits>

namespace core::snapshot {
namespace {

using portable::BinaryReader;
using portable::BinaryWriter;
using portable::DecodeError;

[[nodiscard]] bool valid_trading_state(char state) noexcept {
    return state == 0 || state == 'H' || state == 'T' || state == 'P' ||
           state == 'Q';
}

[[nodiscard]] bool valid_match(const LobEngine::MatchState& state) noexcept {
    if (state.kind > LobEngine::MatchKind::CrossTrade ||
        (!state.broken && state.broken_feed_sequence != 0) ||
        (!state.has_order_id && state.order_id != 0)) {
        return false;
    }
    const bool order_side = state.side == 'B' || state.side == 'S';
    const bool cross_side = state.side == 'O' || state.side == 'C' ||
                            state.side == 'H' || state.side == 'I' ||
                            state.side == 'E';
    switch (state.kind) {
    case LobEngine::MatchKind::DisplayedExecution:
        return order_side && state.has_order_id && state.quantity != 0;
    case LobEngine::MatchKind::NonCrossTrade:
        return order_side && state.printable && state.quantity != 0;
    case LobEngine::MatchKind::CrossTrade:
        return cross_side && state.printable && !state.has_order_id;
    }
    return false;
}

void raw(BinaryWriter& writer, const char* data, std::size_t size) {
    writer.raw(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(data), size});
}

bool raw(BinaryReader& reader, char* data, std::size_t size) noexcept {
    return reader.raw(std::span<std::uint8_t>{
        reinterpret_cast<std::uint8_t*>(data), size});
}

bool encode_payload(const LobEngine::SnapshotInstrument& value,
                    BinaryWriter& writer) {
    if (value.price_scale > lob::domain::Price::maximum_scale ||
        !valid_trading_state(value.trading_state)) return false;
    writer.u16(value.stock_id);
    writer.u64(value.ticker);
    writer.u8(static_cast<std::uint8_t>(value.trading_state));
    writer.u32(value.last_trade_price);
    writer.u64(value.cumulative_volume);
    writer.u8(value.price_scale);
    writer.u64(value.round_lot_size);
    return true;
}

bool encode_payload(const LobEngine::SnapshotOrder& value,
                    BinaryWriter& writer) {
    if (value.shares == 0 || (value.side != 'B' && value.side != 'S')) return false;
    writer.u64(value.order_id);
    writer.u32(value.price);
    writer.u32(value.shares);
    writer.u16(value.stock_id);
    writer.u8(static_cast<std::uint8_t>(value.side));
    raw(writer, value.participant.data(), value.participant.size());
    return true;
}

bool encode_payload(const StockDirectoryRecord& value, BinaryWriter& writer) {
    if (value.stock_locate >= protocol::StockDirectory::MAX_STOCK_LOCATE ||
        !value.instrument.known ||
        !valid_trading_state(value.instrument.trading_state)) return false;
    writer.u32(value.stock_locate);
    raw(writer, value.instrument.ticker, sizeof(value.instrument.ticker));
    writer.u32(value.instrument.round_lot_size);
    writer.u8(static_cast<std::uint8_t>(value.instrument.trading_state));
    writer.boolean(value.instrument.known);
    writer.u32(value.instrument.internal_instrument_id);
    return true;
}

bool encode_payload(const MatchRecord& value, BinaryWriter& writer) {
    if (!valid_match(value.state)) return false;
    writer.u64(value.match_id);
    writer.u16(value.state.stock_id);
    writer.u8(static_cast<std::uint8_t>(value.state.kind));
    writer.u8(static_cast<std::uint8_t>(value.state.side));
    writer.boolean(value.state.printable);
    writer.boolean(value.state.broken);
    writer.boolean(value.state.has_order_id);
    writer.u64(value.state.order_id);
    writer.u64(value.state.quantity);
    writer.u32(value.state.price);
    writer.u64(value.state.feed_sequence);
    writer.u64(value.state.exchange_timestamp);
    writer.u64(value.state.broken_feed_sequence);
    return true;
}

bool encode_payload(const lob::domain::NormalizedEvent& value,
                    BinaryWriter& writer) {
    return SnapshotEventCodec::encode(value, writer);
}

template <typename Value>
std::optional<Value> decode_payload(BinaryReader& reader) noexcept;

template <>
std::optional<LobEngine::SnapshotInstrument> decode_payload(
    BinaryReader& reader) noexcept {
    LobEngine::SnapshotInstrument value{};
    std::uint8_t state = 0;
    if (!reader.u16(value.stock_id) || !reader.u64(value.ticker) ||
        !reader.u8(state) || !reader.u32(value.last_trade_price) ||
        !reader.u64(value.cumulative_volume) || !reader.u8(value.price_scale) ||
        !reader.u64(value.round_lot_size) ||
        value.price_scale > lob::domain::Price::maximum_scale) return std::nullopt;
    value.trading_state = static_cast<char>(state);
    return valid_trading_state(value.trading_state)
        ? std::optional<LobEngine::SnapshotInstrument>{value} : std::nullopt;
}

template <>
std::optional<LobEngine::SnapshotOrder> decode_payload(
    BinaryReader& reader) noexcept {
    LobEngine::SnapshotOrder value{};
    std::uint8_t side = 0;
    if (!reader.u64(value.order_id) || !reader.u32(value.price) ||
        !reader.u32(value.shares) || !reader.u16(value.stock_id) ||
        !reader.u8(side) ||
        !raw(reader, value.participant.data(), value.participant.size())) {
        return std::nullopt;
    }
    value.side = static_cast<char>(side);
    return value.shares != 0 && (value.side == 'B' || value.side == 'S')
        ? std::optional<LobEngine::SnapshotOrder>{value} : std::nullopt;
}

template <>
std::optional<StockDirectoryRecord> decode_payload(
    BinaryReader& reader) noexcept {
    StockDirectoryRecord value{};
    std::uint8_t state = 0;
    if (!reader.u32(value.stock_locate) ||
        !raw(reader, value.instrument.ticker, sizeof(value.instrument.ticker)) ||
        !reader.u32(value.instrument.round_lot_size) || !reader.u8(state) ||
        !reader.boolean(value.instrument.known) ||
        !reader.u32(value.instrument.internal_instrument_id)) return std::nullopt;
    value.instrument.trading_state = static_cast<char>(state);
    return value.stock_locate < protocol::StockDirectory::MAX_STOCK_LOCATE &&
                   value.instrument.known && valid_trading_state(value.instrument.trading_state)
        ? std::optional<StockDirectoryRecord>{value} : std::nullopt;
}

template <>
std::optional<MatchRecord> decode_payload(BinaryReader& reader) noexcept {
    MatchRecord value{};
    std::uint8_t kind = 0;
    std::uint8_t side = 0;
    if (!reader.u64(value.match_id) || !reader.u16(value.state.stock_id) ||
        !reader.u8(kind) || !reader.u8(side) ||
        !reader.boolean(value.state.printable) ||
        !reader.boolean(value.state.broken) ||
        !reader.boolean(value.state.has_order_id) ||
        !reader.u64(value.state.order_id) || !reader.u64(value.state.quantity) ||
        !reader.u32(value.state.price) || !reader.u64(value.state.feed_sequence) ||
        !reader.u64(value.state.exchange_timestamp) ||
        !reader.u64(value.state.broken_feed_sequence) ||
        kind > static_cast<std::uint8_t>(LobEngine::MatchKind::CrossTrade)) {
        return std::nullopt;
    }
    value.state.kind = static_cast<LobEngine::MatchKind>(kind);
    value.state.side = static_cast<char>(side);
    return valid_match(value.state) ? std::optional<MatchRecord>{value}
                                    : std::nullopt;
}

template <typename Value>
DecodeResult finish_decode(BinaryReader& reader, std::size_t consumed) noexcept {
    auto value = decode_payload<Value>(reader);
    if (!value) {
        return {std::nullopt, reader.error() == DecodeError::None
                                  ? DecodeError::InvalidRecord : reader.error(),
                consumed};
    }
    if (!reader.finish()) return {std::nullopt, reader.error(), consumed};
    return {StructuralRecord{*value}, DecodeError::None, consumed};
}

}  // namespace

std::optional<std::vector<std::uint8_t>> SnapshotRecordCodec::encode(
    const StructuralRecord& record) {
    BinaryWriter payload;
    bool valid = false;
    const RecordKind kind = std::visit([&](const auto& value) {
        using Value = std::decay_t<decltype(value)>;
        valid = encode_payload(value, payload);
        if constexpr (std::is_same_v<Value, LobEngine::SnapshotInstrument>) {
            return RecordKind::Instrument;
        } else if constexpr (std::is_same_v<Value, LobEngine::SnapshotOrder>) {
            return RecordKind::Order;
        } else if constexpr (std::is_same_v<Value, StockDirectoryRecord>) {
            return RecordKind::StockDirectory;
        } else if constexpr (std::is_same_v<Value, MatchRecord>) {
            return RecordKind::Match;
        } else {
            return RecordKind::Event;
        }
    }, record);
    if (!valid || payload.bytes().size() > maximum_payload_size) return std::nullopt;

    BinaryWriter frame(frame_header_size + payload.bytes().size());
    frame.u8(static_cast<std::uint8_t>(kind));
    frame.u32(static_cast<std::uint32_t>(payload.bytes().size()));
    frame.raw(payload.bytes());
    return frame.take();
}

DecodeResult SnapshotRecordCodec::decode_one(
    std::span<const std::uint8_t> bytes) noexcept {
    BinaryReader frame{bytes};
    std::uint8_t kind = 0;
    std::uint32_t payload_size = 0;
    if (!frame.u8(kind) || !frame.u32(payload_size)) {
        return {std::nullopt, frame.error(), frame.consumed()};
    }
    if (payload_size > maximum_payload_size) {
        return {std::nullopt, DecodeError::RecordTooLarge, frame.consumed()};
    }
    std::span<const std::uint8_t> payload;
    if (!frame.view(payload_size, payload)) {
        return {std::nullopt, frame.error(), frame.consumed()};
    }
    const std::size_t consumed = frame.consumed();
    BinaryReader reader{payload};
    switch (static_cast<RecordKind>(kind)) {
    case RecordKind::Instrument:
        return finish_decode<LobEngine::SnapshotInstrument>(reader, consumed);
    case RecordKind::Order:
        return finish_decode<LobEngine::SnapshotOrder>(reader, consumed);
    case RecordKind::StockDirectory:
        return finish_decode<StockDirectoryRecord>(reader, consumed);
    case RecordKind::Match:
        return finish_decode<MatchRecord>(reader, consumed);
    case RecordKind::Event: {
        auto event = SnapshotEventCodec::decode(reader);
        if (!event) return {std::nullopt, event.error, consumed};
        if (!reader.finish()) return {std::nullopt, reader.error(), consumed};
        return {StructuralRecord{*event.event}, DecodeError::None, consumed};
    }
    }
    return {std::nullopt, DecodeError::UnsupportedRecord, consumed};
}

}  // namespace core::snapshot
