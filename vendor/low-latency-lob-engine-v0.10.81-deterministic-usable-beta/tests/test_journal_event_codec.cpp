#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

#include "core/JournalEventCodec.h"
#include "core/SnapshotEventCodec.h"

namespace {

using namespace lob::domain;
using core::journal::JournalEventCodec;
using core::portable::BinaryReader;
using core::portable::BinaryWriter;
using core::portable::DecodeError;

SourceContext context(std::uint64_t sequence) {
    const auto session = SessionId::from_text("JOURNAL001");
    assert(session);
    return {{FeedId{1}, ChannelId{2}, *session, TradingDay{20260821}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 1000},
            std::nullopt, std::nullopt, VenueInstrumentId{77},
            VenueTrackingNumber{9}};
}

Price price(std::int64_t value, Price::Scale scale = 4) {
    const auto parsed = Price::from(value, scale);
    assert(parsed);
    return *parsed;
}

VenueCode code(std::string_view value) {
    const auto parsed = VenueCode::from(value);
    assert(parsed);
    return *parsed;
}

std::vector<NormalizedEvent> every_event() {
    std::vector<NormalizedEvent> values;
    values.push_back({context(1), InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{77}, *Symbol::from("FULL"), 4,
        Quantity{100}}});
    values.push_back({context(2), TradingStatusEvent{
        InstrumentId{0}, TradingStatus::Trading, *ReasonCode::from("OPEN")}});
    values.push_back({context(3), RegulatoryStatusEvent{
        InstrumentId{0}, RegulatoryStatusKind::ShortSaleRestriction, 1}});
    values.push_back({context(4), ImbalanceEvent{
        InstrumentId{0}, Quantity{100}, Quantity{10}, ImbalanceSide::Buy,
        price(100), price(101), price(102), CrossType::Opening, code("A")}});
    values.push_back({context(5), ReferencePriceEvent{
        InstrumentId{0}, ReferencePriceKind::Current, price(102)}});
    values.push_back({context(6), MarketParticipantPositionEvent{
        InstrumentId{0}, *ParticipantCode::from("MPID"),
        PrimaryMarketMaker::Yes, code("P"), code("A")}});
    values.push_back({context(7), CircuitBreakerThresholdEvent{
        price(390, 8), price(360, 8), price(330, 8)}});
    values.push_back({context(8), IpoQuotingPeriodEvent{
        InstrumentId{0}, 34'200, IpoReleaseQualifier::Anticipated, price(100)}});
    values.push_back({context(9), AuctionCollarEvent{
        InstrumentId{0}, price(100), price(110), price(90), 2}});
    values.push_back({context(10), OperationalHaltEvent{
        InstrumentId{0}, code("Q"), OperationalStatus::Trading}});
    values.push_back({context(11), DirectListingPriceDiscoveryEvent{
        InstrumentId{0}, true, price(90), price(110), price(101),
        ExchangeTimestamp{50'000'000'000ULL}, price(95), price(105)}});
    values.push_back({context(12), SessionEvent{SessionEventCode::StartOfMessages}});
    values.push_back({context(13), AddOrderEvent{
        InstrumentId{0}, OrderId{1001}, Side::Buy, Quantity{50}, price(101),
        ParticipantCode::from("MPID")}});
    values.push_back({context(14), ExecuteOrderEvent{
        OrderId{1001}, Quantity{10}, MatchId{9001}, price(102), true}});
    values.push_back({context(15), CancelOrderEvent{OrderId{1001}, Quantity{5}}});
    values.push_back({context(16), DeleteOrderEvent{OrderId{1001}}});
    values.push_back({context(17), ReplaceOrderEvent{
        OrderId{1001}, OrderId{1002}, Quantity{35}, price(103)}});
    values.push_back({context(18), TradeEvent{
        InstrumentId{0}, std::nullopt, Side::Sell, Quantity{20}, price(104),
        MatchId{9002}}});
    values.push_back({context(19), CrossTradeEvent{
        InstrumentId{0}, Quantity{1000}, price(105), MatchId{9003},
        CrossType::Closing}});
    values.push_back({context(20), BrokenTradeEvent{MatchId{9002}}});
    AdapterExtensionEvent extension{};
    extension.type_code = 42;
    extension.payload_size = 3;
    extension.payload[0] = std::byte{0xaa};
    extension.payload[1] = std::byte{0xbb};
    extension.payload[2] = std::byte{0xcc};
    values.push_back({context(21), extension});
    return values;
}

std::vector<std::uint8_t> encode(const NormalizedEvent& event) {
    BinaryWriter writer;
    assert(JournalEventCodec::encode(event, writer));
    return writer.take();
}

void test_all_21_events_round_trip_canonically() {
    const auto values = every_event();
    assert(values.size() == 21);
    for (const auto& value : values) {
        const auto bytes = encode(value);
        BinaryReader reader{bytes};
        const auto decoded = JournalEventCodec::decode(reader);
        assert(decoded && reader.finish());
        assert(decoded.event->kind() == value.kind());
        assert(decoded.event->context == value.context);
        assert(encode(*decoded.event) == bytes);
    }
}

void test_snapshot_state_encoding_is_reused_exactly() {
    const auto values = every_event();
    for (std::size_t index = 0; index < 11; ++index) {
        BinaryWriter snapshot_writer;
        assert(core::snapshot::SnapshotEventCodec::encode(
            values[index], snapshot_writer));
        assert(snapshot_writer.bytes() == encode(values[index]));
    }
}

void test_every_prefix_and_trailing_bytes_are_rejected() {
    for (const auto& value : every_event()) {
        const auto bytes = encode(value);
        for (std::size_t size = 0; size < bytes.size(); ++size) {
            BinaryReader reader{std::span<const std::uint8_t>{bytes.data(), size}};
            assert(!JournalEventCodec::decode(reader));
        }
        auto trailing = bytes;
        trailing.push_back(0);
        BinaryReader reader{trailing};
        assert(JournalEventCodec::decode(reader));
        assert(!reader.finish() && reader.error() == DecodeError::TrailingBytes);
    }
}

void test_invalid_kinds_and_domains_are_rejected() {
    const std::vector<std::uint8_t> unknown{255};
    BinaryReader unknown_reader{unknown};
    const auto unknown_result = JournalEventCodec::decode(unknown_reader);
    assert(!unknown_result && unknown_result.error == DecodeError::UnsupportedRecord);

    BinaryWriter invalid_side;
    invalid_side.u8(static_cast<std::uint8_t>(
        core::journal::JournalEventKind::AddOrder));
    invalid_side.source_context(context(1));
    invalid_side.strong(InstrumentId{0});
    invalid_side.strong(OrderId{1});
    invalid_side.u8(2);
    BinaryReader side_reader{invalid_side.bytes()};
    const auto side_result = JournalEventCodec::decode(side_reader);
    assert(!side_result && side_result.error == DecodeError::InvalidRecord);

    auto invalid_add = every_event()[12];
    std::get<AddOrderEvent>(invalid_add.payload).side = static_cast<Side>(2);
    BinaryWriter writer;
    assert(!JournalEventCodec::encode(invalid_add, writer));

    auto invalid_cross = every_event()[18];
    std::get<CrossTradeEvent>(invalid_cross.payload).cross_type = CrossType::Unknown;
    BinaryWriter cross_writer;
    assert(!JournalEventCodec::encode(invalid_cross, cross_writer));

    auto invalid_extension = every_event()[20];
    std::get<AdapterExtensionEvent>(invalid_extension.payload).payload_size = 33;
    BinaryWriter extension_writer;
    assert(!JournalEventCodec::encode(invalid_extension, extension_writer));
}

}  // namespace

int main() {
    test_all_21_events_round_trip_canonically();
    test_snapshot_state_encoding_is_reused_exactly();
    test_every_prefix_and_trailing_bytes_are_rejected();
    test_invalid_kinds_and_domains_are_rejected();
    std::cout << "Journal normalized-event codec tests passed\n";
    return 0;
}
