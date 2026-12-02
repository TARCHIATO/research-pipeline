#include <cassert>
#include <cstdint>
#include <iostream>

#include "core/LobEngine.h"

namespace {

using namespace lob::domain;

SourceContext context(uint64_t sequence) {
    const auto session = SessionId::from_text("AUXSTATE01");
    assert(session);
    return {{FeedId{1}, ChannelId{2}, *session, TradingDay{20260814}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 1'000},
            std::nullopt, std::nullopt, VenueInstrumentId{7},
            VenueTrackingNumber{9}};
}

VenueCode code(std::string_view value) {
    const auto parsed = VenueCode::from(value);
    assert(parsed);
    return *parsed;
}

Price price(int64_t mantissa, Price::Scale scale = 4) {
    const auto parsed = Price::from(mantissa, scale);
    assert(parsed);
    return *parsed;
}

NormalizedEvent directory() {
    return {context(1), InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{7}, *Symbol::from("AUX"), 4,
        Quantity{100}, code("Q"), code("N"), false, code("C"), code("AB"),
        code("P"), code("N"), code("Y"), code("1"), code("Y"), 3,
        code("N")}};
}

void apply(LobEngine& engine, uint64_t sequence, EventPayload payload) {
    const auto result = engine.apply({context(sequence), payload});
    assert(result.status() == TransitionStatus::Applied);
}

void test_per_instrument_and_market_state_is_retained() {
    LobEngine engine(8, 8);
    assert(engine.apply(directory()).status() == TransitionStatus::Applied);
    const auto base_digest = engine.state_digest();

    apply(engine, 2, TradingStatusEvent{
        InstrumentId{0}, TradingStatus::Paused, *ReasonCode::from("LUDP")});
    apply(engine, 3, RegulatoryStatusEvent{
        InstrumentId{0}, RegulatoryStatusKind::ShortSaleRestriction, 2});
    apply(engine, 4, RegulatoryStatusEvent{
        InstrumentId{0}, RegulatoryStatusKind::RetailPriceImprovement, 3});
    apply(engine, 5, ImbalanceEvent{
        InstrumentId{0}, Quantity{1'000}, Quantity{250}, ImbalanceSide::Buy,
        price(1'240'000), price(1'245'000), price(1'250'000),
        CrossType::Opening, code("A")});
    apply(engine, 6, ReferencePriceEvent{
        InstrumentId{0}, ReferencePriceKind::Current, price(1'250'000)});
    apply(engine, 7, IpoQuotingPeriodEvent{
        InstrumentId{0}, 34'200, IpoReleaseQualifier::Anticipated,
        price(1'200'000)});
    apply(engine, 8, AuctionCollarEvent{
        InstrumentId{0}, price(1'250'000), price(1'300'000),
        price(1'200'000), 2});
    apply(engine, 9, OperationalHaltEvent{
        InstrumentId{0}, code("Q"), OperationalStatus::Halted});
    apply(engine, 10, OperationalHaltEvent{
        InstrumentId{0}, code("B"), OperationalStatus::Trading});
    apply(engine, 11, OperationalHaltEvent{
        InstrumentId{0}, code("X"), OperationalStatus::Halted});
    apply(engine, 12, DirectListingPriceDiscoveryEvent{
        InstrumentId{0}, true, price(1'100'000), price(1'400'000),
        price(1'260'000), ExchangeTimestamp{50'000'000'000ULL},
        price(1'150'000), price(1'350'000)});
    apply(engine, 13, CircuitBreakerThresholdEvent{
        price(3'900'000'000LL, 8), price(3'600'000'000LL, 8),
        price(3'300'000'000LL, 8)});
    apply(engine, 14, RegulatoryStatusEvent{
        std::nullopt, RegulatoryStatusKind::MarketWideCircuitBreaker, 2});

    const auto* state = engine.auxiliary_state(0);
    assert(state != nullptr && state->directory);
    assert(state->directory->value.etp_leverage_factor == 3);
    assert(state->trading_status->value.reason.view() == "LUDP");
    assert(state->trading_status->context.feed_sequence == FeedSequence{2});
    const auto short_sale = static_cast<std::size_t>(
        RegulatoryStatusKind::ShortSaleRestriction);
    const auto retail = static_cast<std::size_t>(
        RegulatoryStatusKind::RetailPriceImprovement);
    assert(state->regulatory_status[short_sale]->value.value == 2);
    assert(state->regulatory_status[retail]->value.value == 3);
    assert(state->imbalance->value.imbalance_quantity == Quantity{250});
    const auto current = static_cast<std::size_t>(ReferencePriceKind::Current);
    assert(state->reference_prices[current]->value.price == price(1'250'000));
    assert(state->ipo_quoting->value.release_seconds_since_midnight == 34'200);
    assert(state->auction_collar->value.extension_number == 2);
    assert(state->operational_halts[0]->value.status == OperationalStatus::Halted);
    assert(state->operational_halts[1]->value.status == OperationalStatus::Trading);
    assert(state->operational_halts[2]->value.status == OperationalStatus::Halted);
    assert(state->direct_listing->value.near_execution_time ==
           ExchangeTimestamp{50'000'000'000ULL});

    const auto& market = engine.market_auxiliary_state();
    assert(market.circuit_breaker_thresholds);
    assert(market.circuit_breaker_thresholds->value.level_one ==
           price(3'900'000'000LL, 8));
    const auto mwcb = static_cast<std::size_t>(
        RegulatoryStatusKind::MarketWideCircuitBreaker);
    assert(market.regulatory_status[mwcb]->value.value == 2);
    assert(engine.check_consistency().valid());
    const auto complete_digest = engine.state_digest();
    assert(base_digest && complete_digest && *base_digest != *complete_digest);
}

void test_unknown_auxiliary_instrument_quarantines_without_state() {
    LobEngine engine(4, 4);
    const NormalizedEvent event{context(1), ReferencePriceEvent{
        InstrumentId{3}, ReferencePriceKind::Far, price(1'000'000)}};
    const auto result = engine.apply(event);
    assert(result.status() == TransitionStatus::Quarantined);
    assert(result.error() == ErrorCode::UnknownInstrument);
    assert(engine.auxiliary_state(3) == nullptr);
}

void test_participant_positions_update_in_place_and_saturate() {
    LobEngine engine(4, 4, nullptr, 2);
    assert(engine.apply(directory()).status() == TransitionStatus::Applied);
    apply(engine, 2, MarketParticipantPositionEvent{
        InstrumentId{0}, *ParticipantCode::from("ABCD"), PrimaryMarketMaker::Yes,
        code("P"), code("A")});
    assert(engine.participant_position_count() == 1);
    const auto first_digest = engine.state_digest();

    apply(engine, 3, MarketParticipantPositionEvent{
        InstrumentId{0}, *ParticipantCode::from("ABCD"), PrimaryMarketMaker::No,
        code("N"), code("W")});
    assert(engine.participant_position_count() == 1);
    const auto* updated = engine.participant_position(0, "ABCD");
    assert(updated && updated->context.feed_sequence == FeedSequence{3});
    assert(updated->value.participant_state.view() == "W");
    assert(first_digest && engine.state_digest() != first_digest);

    apply(engine, 4, MarketParticipantPositionEvent{
        InstrumentId{0}, *ParticipantCode::from("WXYZ"), PrimaryMarketMaker::No,
        code("S"), code("E")});
    assert(engine.participant_position_count() == 2);
    const NormalizedEvent overflow{context(5), MarketParticipantPositionEvent{
        InstrumentId{0}, *ParticipantCode::from("EFGH"), PrimaryMarketMaker::No,
        code("R"), code("S")}};
    const auto failure = engine.apply(overflow);
    assert(failure.status() == TransitionStatus::CapacityExhausted);
    assert(engine.participant_position(0, "ABCD") != nullptr);
    assert(engine.participant_position(0, "WXYZ") != nullptr);
    assert(engine.participant_position(0, "EFGH") == nullptr);
}

}  // namespace

int main() {
    test_per_instrument_and_market_state_is_retained();
    test_unknown_auxiliary_instrument_quarantines_without_state();
    test_participant_positions_update_in_place_and_saturate();
    std::cout << "Auxiliary state tests passed\n";
    return 0;
}
