#include <cassert>
#include <iostream>
#include <memory>

#include "core/LobEngine.h"
#include "core/PublicationRing.h"

namespace {

using namespace lob::domain;

constexpr auto session = SessionId::from_text("0123456789");

SourceContext context(uint64_t sequence = 1, uint64_t timestamp = 100) {
    return {{FeedId{1}, ChannelId{1}, *session, TradingDay{20260813}},
            FeedSequence{sequence}, ExchangeTimestamp{timestamp},
            std::nullopt, std::nullopt};
}

NormalizedEvent directory_event() {
    return {context(), InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{7}, *Symbol::from("TEST"), 4,
        Quantity{100}}};
}

NormalizedEvent add_event(uint64_t order_id = 42, uint64_t quantity = 100) {
    return {context(2), AddOrderEvent{
        InstrumentId{0}, OrderId{order_id}, Side::Buy, Quantity{quantity},
        *Price::from(1'250'000, 4), std::nullopt}};
}

void test_apply_lifecycle_and_publication() {
    auto channel = std::make_unique<core::PublicationChannel>();
    LobEngine engine(32, 64, channel.get());

    auto result = engine.apply(directory_event());
    assert(result.status() == TransitionStatus::Applied);
    assert(engine.instrument_count() == 1);
    const NormalizedEvent market_open{
        context(2), SessionEvent{SessionEventCode::StartOfMarketHours}};
    assert(engine.apply(market_open).status() == TransitionStatus::Applied);

    result = engine.apply(add_event());
    assert(result.status() == TransitionStatus::Applied);
    assert(engine.get_order_shares(42) == 100);

    const NormalizedEvent execute{context(3), ExecuteOrderEvent{
        OrderId{42}, Quantity{25}, MatchId{9001}, std::nullopt}};
    result = engine.apply(execute);
    assert(result.status() == TransitionStatus::Applied);
    assert(engine.get_order_shares(42) == 75);

    const NormalizedEvent cancel{context(4), CancelOrderEvent{OrderId{42}, Quantity{5}}};
    assert(engine.apply(cancel).status() == TransitionStatus::Applied);
    assert(engine.get_order_shares(42) == 70);

    const NormalizedEvent replace{context(5), ReplaceOrderEvent{
        OrderId{42}, OrderId{43}, Quantity{80}, *Price::from(1'260'000, 4)}};
    assert(engine.apply(replace).status() == TransitionStatus::Applied);
    assert(engine.get_order_shares(42) == 0);
    assert(engine.get_order_shares(43) == 80);

    const NormalizedEvent remove{context(6), DeleteOrderEvent{OrderId{43}}};
    assert(engine.apply(remove).status() == TransitionStatus::Applied);
    assert(engine.get_order_shares(43) == 0);

    BookEvent published{};
    assert(channel->try_consume(published));
    assert(published.type == BookEventType::ADD && published.order_id == 42);
    assert(channel->try_consume(published));
    assert(published.type == BookEventType::EXECUTE && published.order_id2 == 9001);
}

void test_trade_and_status_views() {
    LobEngine engine(32, 64);
    assert(engine.apply(directory_event()).status() == TransitionStatus::Applied);

    const NormalizedEvent status{context(2), TradingStatusEvent{
        InstrumentId{0}, TradingStatus::Halted, *ReasonCode::from("NEWS")}};
    assert(engine.apply(status).status() == TransitionStatus::Applied);
    assert(engine.is_halted(static_cast<uint16_t>(0)));

    const NormalizedEvent trade{context(3), TradeEvent{
        InstrumentId{0}, OrderId{999}, Side::Sell, Quantity{50},
        *Price::from(1'270'000, 4), MatchId{500}}};
    assert(engine.apply(trade).status() == TransitionStatus::Applied);
    assert(engine.get_last_trade_price("TEST") == 1'270'000);
    assert(engine.get_cumulative_volume("TEST") == 50);

    const NormalizedEvent cross{context(4), CrossTradeEvent{
        InstrumentId{0}, Quantity{150}, *Price::from(1'280'000, 4),
        MatchId{501}, CrossType::Opening}};
    assert(engine.apply(cross).status() == TransitionStatus::Applied);
    assert(engine.get_cumulative_volume("TEST") == 200);

    const NormalizedEvent empty_cross{context(5), CrossTradeEvent{
        InstrumentId{0}, Quantity{0}, *Price::from(1'280'000, 4),
        MatchId{502}, CrossType::Closing}};
    assert(engine.apply(empty_cross).status() == TransitionStatus::Applied);
    assert(engine.get_cumulative_volume("TEST") == 200);

    const NormalizedEvent large_cross{context(6), CrossTradeEvent{
        InstrumentId{0}, Quantity{5'000'000'000ULL},
        *Price::from(1'280'000, 4), MatchId{503}, CrossType::HaltOrIpo}};
    assert(engine.apply(large_cross).status() == TransitionStatus::Applied);
    assert(engine.get_cumulative_volume("TEST") == 5'000'000'200ULL);
}

void test_invalid_transition_quarantines_session() {
    LobEngine engine(32, 64);
    assert(engine.apply(directory_event()).status() == TransitionStatus::Applied);
    assert(engine.apply(add_event()).status() == TransitionStatus::Applied);

    const NormalizedEvent excessive_cancel{
        context(3), CancelOrderEvent{OrderId{42}, Quantity{101}}};
    const auto failure = engine.apply(excessive_cancel);
    assert(failure.status() == TransitionStatus::Quarantined);
    assert(failure.error() == ErrorCode::InvalidQuantityTransition);
    assert(engine.validity() == StateValidity::Quarantined);
    assert(engine.get_order_shares(42) == 100);

    const auto blocked = engine.apply(add_event(43));
    assert(blocked.status() == TransitionStatus::Quarantined);
    assert(engine.get_order_shares(43) == 0);
}

void test_opaque_order_ids_are_independent_of_numeric_magnitude() {
    LobEngine engine(32, 64);
    assert(engine.apply(directory_event()).status() == TransitionStatus::Applied);
    constexpr uint64_t huge_id = 9'000'000'000ULL;
    const auto result = engine.apply(add_event(huge_id));
    assert(result.status() == TransitionStatus::Applied);
    assert(engine.get_order_shares(huge_id) == 100);
    assert(engine.order_map_capacity() == 64);
    assert(engine.active_order_count() == 1);
}

void test_active_order_capacity_fails_bounded() {
    LobEngine engine(2, 2);
    assert(engine.apply(directory_event()).status() == TransitionStatus::Applied);
    assert(engine.apply(add_event(UINT64_MAX)).status() == TransitionStatus::Applied);
    assert(engine.apply(add_event(9'000'000'000ULL)).status() == TransitionStatus::Applied);
    const auto failure = engine.apply(add_event(7));
    assert(failure.status() == TransitionStatus::CapacityExhausted);
    assert(failure.error() == ErrorCode::CapacityExhausted);
    assert(engine.validity() == StateValidity::Quarantined);
    assert(engine.order_map_capacity() == 2);
    assert(engine.active_order_count() == 2);
}

void test_duplicate_order_quarantines_without_overwrite() {
    LobEngine engine(32, 64);
    assert(engine.apply(directory_event()).status() == TransitionStatus::Applied);
    assert(engine.apply(add_event()).status() == TransitionStatus::Applied);
    const auto duplicate = engine.apply(add_event(42, 200));
    assert(duplicate.error() == ErrorCode::DuplicateOrder);
    assert(engine.get_order_shares(42) == 100);
}

void test_recovery_suppresses_publication_until_verified_completion() {
    auto channel = std::make_unique<core::PublicationChannel>();
    LobEngine engine(32, 64, channel.get());
    assert(engine.apply(directory_event()).status() == TransitionStatus::Applied);
    const NormalizedEvent market_open{
        context(2), SessionEvent{SessionEventCode::StartOfMarketHours}};
    assert(engine.apply(market_open).status() == TransitionStatus::Applied);
    assert(engine.validity() == StateValidity::Valid);

    const ProcessingError gap{
        context(3), ErrorCode::ForwardSequenceGap,
        ErrorClass::RecoverableAnomaly, ErrorScope::Session,
        FeedSequence{3}, std::nullopt, std::nullopt,
        StateValidity::Valid, StateValidity::Recovering};
    assert(engine.handle_error(gap).status() ==
           TransitionStatus::RecoveryRequired);
    assert(engine.validity() == StateValidity::Recovering);
    assert(engine.apply(market_open).status() == TransitionStatus::Applied);
    assert(engine.validity() == StateValidity::Recovering);
    assert(engine.apply(add_event(100)).status() == TransitionStatus::Applied);
    BookEvent published{};
    assert(!channel->try_consume(published));

    const auto completed = engine.complete_recovery();
    assert(completed.status() == TransitionStatus::Applied);
    assert(completed.validity_before() == StateValidity::Recovering);
    assert(completed.validity_after() == StateValidity::Valid);
    assert(engine.apply(add_event(101)).status() == TransitionStatus::Applied);
    assert(channel->try_consume(published));
    assert(published.type == BookEventType::ADD && published.order_id == 101);
    assert(!channel->try_consume(published));
}

}  // namespace

int main() {
    test_apply_lifecycle_and_publication();
    test_trade_and_status_views();
    test_invalid_transition_quarantines_session();
    test_opaque_order_ids_are_independent_of_numeric_magnitude();
    test_active_order_capacity_fails_bounded();
    test_duplicate_order_quarantines_without_overwrite();
    test_recovery_suppresses_publication_until_verified_completion();
    std::cout << "Engine apply tests passed\n";
    return 0;
}
