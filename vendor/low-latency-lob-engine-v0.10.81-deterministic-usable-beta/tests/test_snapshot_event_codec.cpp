#include <cassert>
#include <cstdint>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

#include "core/SnapshotRecordCodec.h"

namespace {

using namespace lob::domain;
using core::portable::DecodeError;
using core::snapshot::SnapshotRecordCodec;
using core::snapshot::StructuralRecord;

SourceContext context(std::uint64_t sequence) {
    const auto session = SessionId::from_text("EVENTREC01");
    assert(session);
    return {{FeedId{1}, ChannelId{2}, *session, TradingDay{20260821}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 1'000},
            CaptureTimestamp{sequence * 2'000}, ReceiveTimestamp{sequence * 3'000},
            VenueInstrumentId{77}, VenueTrackingNumber{9}};
}

VenueCode code(std::string_view value) {
    const auto parsed = VenueCode::from(value);
    assert(parsed);
    return *parsed;
}

Price price(std::int64_t mantissa, Price::Scale scale = 4) {
    const auto parsed = Price::from(mantissa, scale);
    assert(parsed);
    return *parsed;
}

std::vector<NormalizedEvent> events() {
    std::vector<NormalizedEvent> values;
    values.push_back({context(1), InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{77}, *Symbol::from("FULL"), 4,
        Quantity{100}, code("Q"), code("N"), false, code("C"), code("AB"),
        code("P"), code("N"), code("Y"), code("1"), code("Y"), 3, code("N")}});
    values.push_back({context(2), TradingStatusEvent{
        InstrumentId{0}, TradingStatus::Trading, *ReasonCode::from("OPEN")}});
    values.push_back({context(3), RegulatoryStatusEvent{
        InstrumentId{0}, RegulatoryStatusKind::ShortSaleRestriction, 2}});
    values.push_back({context(4), RegulatoryStatusEvent{
        std::nullopt, RegulatoryStatusKind::MarketWideCircuitBreaker, 1}});
    values.push_back({context(5), ImbalanceEvent{
        InstrumentId{0}, Quantity{1'000}, Quantity{250}, ImbalanceSide::Buy,
        price(1'240'000), price(1'245'000), price(1'250'000),
        CrossType::Opening, code("A")}});
    values.push_back({context(6), ReferencePriceEvent{
        InstrumentId{0}, ReferencePriceKind::Current, price(1'250'000)}});
    values.push_back({context(7), MarketParticipantPositionEvent{
        InstrumentId{0}, *ParticipantCode::from("MPID"),
        PrimaryMarketMaker::Yes, code("P"), code("A")}});
    values.push_back({context(8), CircuitBreakerThresholdEvent{
        price(3'900'000'000LL, 8), price(3'600'000'000LL, 8),
        price(3'300'000'000LL, 8)}});
    values.push_back({context(9), IpoQuotingPeriodEvent{
        InstrumentId{0}, 34'200, IpoReleaseQualifier::Anticipated,
        price(1'200'000)}});
    values.push_back({context(10), AuctionCollarEvent{
        InstrumentId{0}, price(1'250'000), price(1'300'000),
        price(1'200'000), 2}});
    values.push_back({context(11), OperationalHaltEvent{
        InstrumentId{0}, code("Q"), OperationalStatus::Trading}});
    values.push_back({context(12), DirectListingPriceDiscoveryEvent{
        InstrumentId{0}, true, price(1'100'000), price(1'400'000),
        price(1'260'000), ExchangeTimestamp{50'000'000'000ULL},
        price(1'150'000), price(1'350'000)}});
    return values;
}

void test_every_authoritative_event_round_trips_canonically() {
    for (const auto& event : events()) {
        const auto encoded = SnapshotRecordCodec::encode(StructuralRecord{event});
        assert(encoded);
        const auto decoded = SnapshotRecordCodec::decode_one(*encoded);
        assert(decoded && decoded.consumed == encoded->size());
        const auto* restored = std::get_if<NormalizedEvent>(&*decoded.record);
        assert(restored && restored->kind() == event.kind());
        assert(restored->context == event.context);
        const auto reencoded = SnapshotRecordCodec::encode(*decoded.record);
        assert(reencoded && *reencoded == *encoded);
    }
}

void test_every_event_frame_prefix_is_rejected() {
    for (const auto& event : events()) {
        const auto encoded = *SnapshotRecordCodec::encode(StructuralRecord{event});
        for (std::size_t size = 0; size < encoded.size(); ++size) {
            const auto decoded = SnapshotRecordCodec::decode_one(
                std::span<const std::uint8_t>{encoded.data(), size});
            assert(!decoded && decoded.error == DecodeError::Truncated);
        }
    }
}

void test_live_mutations_and_invalid_state_events_are_not_persistable() {
    const NormalizedEvent add{context(1), AddOrderEvent{
        InstrumentId{0}, OrderId{1}, Side::Buy, Quantity{10},
        price(1'000'000), std::nullopt}};
    assert(!SnapshotRecordCodec::encode(StructuralRecord{add}));

    const NormalizedEvent unknown_status{context(2), TradingStatusEvent{
        InstrumentId{0}, TradingStatus::Unknown, *ReasonCode::from("BAD")}};
    assert(!SnapshotRecordCodec::encode(StructuralRecord{unknown_status}));

    const NormalizedEvent wrong_scale{context(3), CircuitBreakerThresholdEvent{
        price(100, 4), price(90, 4), price(80, 4)}};
    assert(!SnapshotRecordCodec::encode(StructuralRecord{wrong_scale}));

    const NormalizedEvent invalid_market{context(4), OperationalHaltEvent{
        InstrumentId{0}, code("Z"), OperationalStatus::Trading}};
    assert(!SnapshotRecordCodec::encode(StructuralRecord{invalid_market}));

    const NormalizedEvent invalid_time{context(5), DirectListingPriceDiscoveryEvent{
        InstrumentId{0}, true, price(1), price(2), price(1),
        ExchangeTimestamp{86'400'000'000'000ULL}, price(1), price(2)}};
    assert(!SnapshotRecordCodec::encode(StructuralRecord{invalid_time}));
}

void test_unknown_event_kind_and_trailing_payload_are_rejected() {
    auto unknown = *SnapshotRecordCodec::encode(StructuralRecord{events().front()});
    unknown[SnapshotRecordCodec::frame_header_size] = 99;
    auto decoded = SnapshotRecordCodec::decode_one(unknown);
    assert(!decoded && decoded.error == DecodeError::UnsupportedRecord);

    auto trailing = *SnapshotRecordCodec::encode(StructuralRecord{events().back()});
    ++trailing[1];
    trailing.push_back(0);
    decoded = SnapshotRecordCodec::decode_one(trailing);
    assert(!decoded && decoded.error == DecodeError::TrailingBytes);
}

}  // namespace

int main() {
    test_every_authoritative_event_round_trips_canonically();
    test_every_event_frame_prefix_is_rejected();
    test_live_mutations_and_invalid_state_events_are_not_persistable();
    test_unknown_event_kind_and_trailing_payload_are_rejected();
    std::cout << "Snapshot state event codec tests passed\n";
    return 0;
}
