#include <cassert>
#include <iostream>
#include <type_traits>
#include <variant>

#include "lob/domain/Result.h"

namespace {

using namespace lob::domain;

constexpr auto session = SessionId::from_text("0123456789");
constexpr SourceContext context{
    {FeedId{1}, ChannelId{2}, *session, TradingDay{20260813}},
    FeedSequence{77}, ExchangeTimestamp{123456}, std::nullopt, std::nullopt};

void test_bounded_text() {
    constexpr auto symbol = Symbol::from("BRK.B");
    static_assert(symbol.has_value());
    static_assert(symbol->view() == "BRK.B");
    static_assert(!Symbol::from("SYMBOL-IS-LONGER-THAN-16").has_value());
    assert(symbol->size() == 5);
}

void test_normalized_event_payload() {
    constexpr auto price = Price::from(1'250'000, 4);
    constexpr auto participant = ParticipantCode::from("ABCD");
    constexpr NormalizedEvent event{
        context,
        AddOrderEvent{InstrumentId{11}, OrderId{9001}, Side::Buy,
                      Quantity{250}, *price, participant},
    };

    static_assert(event.kind() == EventKind::AddOrder);
    static_assert(std::holds_alternative<AddOrderEvent>(event.payload));
    static_assert(std::get<AddOrderEvent>(event.payload).order_id.value() == 9001);
    static_assert(std::get<AddOrderEvent>(event.payload).participant->view() == "ABCD");

    const DecodeOutcome outcome{event};
    assert(std::holds_alternative<NormalizedEvent>(outcome));
    assert(std::get<NormalizedEvent>(outcome).context.feed_sequence.value() == 77);
}

void test_complete_nasdaq_vocabulary() {
    constexpr auto q = VenueCode::from("Q");
    constexpr auto normal = VenueCode::from("N");
    constexpr auto common = VenueCode::from("C");
    constexpr auto subtype = VenueCode::from("  ");
    constexpr auto production = VenueCode::from("P");
    constexpr auto yes = VenueCode::from("Y");
    constexpr auto tier = VenueCode::from("1");
    constexpr auto no = VenueCode::from("N");
    constexpr auto symbol = Symbol::from("TEST");
    constexpr auto price4 = Price::from(1'000'000, 4);
    constexpr auto price8 = Price::from(5'000'000'000, 8);

    constexpr InstrumentDirectoryEvent directory{
        InstrumentId{8}, VenueInstrumentId{22}, *symbol, 4, Quantity{100},
        *q, *normal, false, *common, *subtype, *production, *no, *no,
        *tier, *yes, 3, *no};
    static_assert(directory.etp_leverage_factor == 3);
    static_assert(directory.issue_classification.view() == "C");

    constexpr NormalizedEvent threshold{
        context, CircuitBreakerThresholdEvent{*price8, *price8, *price8}};
    static_assert(threshold.kind() == EventKind::CircuitBreakerThreshold);

    constexpr NormalizedEvent direct_listing{
        context, DirectListingPriceDiscoveryEvent{
            InstrumentId{8}, true, *price4, *price4, *price4,
            ExchangeTimestamp{100}, *price4, *price4}};
    static_assert(direct_listing.kind() ==
                  EventKind::DirectListingPriceDiscovery);

    constexpr ExecuteOrderEvent priced_execution{
        OrderId{1}, Quantity{5}, MatchId{2}, price4, true};
    static_assert(priced_execution.printable == true);

    constexpr SourceContext traced_context{
        context.source, context.feed_sequence, context.exchange_timestamp,
        std::nullopt, std::nullopt, VenueInstrumentId{22},
        VenueTrackingNumber{9}};
    static_assert(traced_context.venue_instrument_id->value() == 22);
    static_assert(traced_context.tracking_number->value() == 9);
}

void test_structured_error() {
    constexpr ProcessingError failure{
        context, ErrorCode::ForwardSequenceGap, ErrorClass::RecoverableAnomaly,
        ErrorScope::Session, FeedSequence{76}, std::nullopt, std::nullopt,
        StateValidity::Valid, StateValidity::Recovering};
    constexpr DecodeOutcome outcome{failure};

    static_assert(std::holds_alternative<ProcessingError>(outcome));
    static_assert(std::get<ProcessingError>(outcome).expected_sequence->value() == 76);
    static_assert(std::get<ProcessingError>(outcome).context.feed_sequence.value() == 77);
}

void test_transition_results() {
    constexpr auto applied = TransitionResult::applied(StateValidity::Valid);
    static_assert(applied.status() == TransitionStatus::Applied);
    static_assert(applied.state_mutated());
    static_assert(applied.official_publication_allowed());

    constexpr auto rejected = TransitionResult::rejected(
        StateValidity::Valid, ErrorCode::InvalidFieldValue);
    static_assert(!rejected.state_mutated());
    static_assert(rejected.validity_after() == StateValidity::Valid);

    constexpr auto recovery = TransitionResult::recovery_required(StateValidity::Valid);
    static_assert(recovery.validity_after() == StateValidity::Recovering);
    static_assert(!recovery.official_publication_allowed());

    constexpr auto quarantine = TransitionResult::quarantined(
        StateValidity::Recovering, ErrorCode::RecoveryFailed);
    static_assert(quarantine.validity_after() == StateValidity::Quarantined);
    static_assert(quarantine.error() == ErrorCode::RecoveryFailed);

    constexpr auto capacity = TransitionResult::capacity_exhausted(StateValidity::Valid);
    static_assert(capacity.status() == TransitionStatus::CapacityExhausted);
    static_assert(capacity.validity_after() == StateValidity::Quarantined);
}

static_assert(std::is_trivially_destructible_v<NormalizedEvent>);
static_assert(std::is_nothrow_move_constructible_v<NormalizedEvent>);
static_assert(sizeof(AdapterExtensionEvent::payload) == 32);

}  // namespace

int main() {
    test_bounded_text();
    test_normalized_event_payload();
    test_complete_nasdaq_vocabulary();
    test_structured_error();
    test_transition_results();
    std::cout << "Normalized event and result tests passed\n";
    return 0;
}
