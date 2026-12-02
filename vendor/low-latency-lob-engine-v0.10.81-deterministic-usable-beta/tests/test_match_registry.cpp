#include <cassert>
#include <cstdint>
#include <iostream>

#include "core/LobEngine.h"

namespace {

using namespace lob::domain;

SourceContext context(uint64_t sequence) {
    const auto session = SessionId::from_text("MATCHREG01");
    assert(session);
    return {{FeedId{1}, ChannelId{1}, *session, TradingDay{20260814}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 100},
            std::nullopt, std::nullopt};
}

Price price(int64_t value) {
    const auto parsed = Price::from(value, 4);
    assert(parsed);
    return *parsed;
}

void seed(LobEngine& engine) {
    assert(engine.apply({context(1), InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{7}, *Symbol::from("MATCH"), 4,
        Quantity{100}}}).status() == TransitionStatus::Applied);
}

void applied(LobEngine& engine, uint64_t sequence, EventPayload payload) {
    assert(engine.apply({context(sequence), payload}).status() ==
           TransitionStatus::Applied);
}

void test_matches_and_broken_trades_correct_tape_only() {
    LobEngine engine(8, 8, nullptr, 8, 8);
    seed(engine);
    applied(engine, 2, AddOrderEvent{
        InstrumentId{0}, OrderId{42}, Side::Buy, Quantity{100},
        price(1'250'000), std::nullopt});
    applied(engine, 3, ExecuteOrderEvent{
        OrderId{42}, Quantity{25}, MatchId{100}, std::nullopt, std::nullopt});
    assert(engine.get_order_shares(42) == 75);
    assert(engine.get_cumulative_volume("MATCH") == 25);
    assert(engine.get_last_trade_price("MATCH") == 1'250'000);

    applied(engine, 4, ExecuteOrderEvent{
        OrderId{42}, Quantity{5}, MatchId{101}, price(1'260'000), false});
    assert(engine.get_order_shares(42) == 70);
    assert(engine.get_cumulative_volume("MATCH") == 25);

    applied(engine, 5, TradeEvent{
        InstrumentId{0}, std::nullopt, Side::Sell, Quantity{50},
        price(1'270'000), MatchId{102}});
    applied(engine, 6, CrossTradeEvent{
        InstrumentId{0}, Quantity{150}, price(1'280'000), MatchId{103},
        CrossType::Closing});
    assert(engine.get_cumulative_volume("MATCH") == 225);
    assert(engine.get_last_trade_price("MATCH") == 1'280'000);
    assert(engine.match_count() == 4);

    applied(engine, 7, BrokenTradeEvent{MatchId{103}});
    assert(engine.get_cumulative_volume("MATCH") == 75);
    assert(engine.get_last_trade_price("MATCH") == 1'270'000);
    applied(engine, 8, BrokenTradeEvent{MatchId{102}});
    assert(engine.get_cumulative_volume("MATCH") == 25);
    assert(engine.get_last_trade_price("MATCH") == 1'250'000);
    applied(engine, 9, BrokenTradeEvent{MatchId{101}});
    assert(engine.get_cumulative_volume("MATCH") == 25);
    applied(engine, 10, BrokenTradeEvent{MatchId{100}});
    assert(engine.get_cumulative_volume("MATCH") == 0);
    assert(engine.get_last_trade_price("MATCH") == 0);
    assert(engine.get_order_shares(42) == 70);
    assert(engine.match_state(100)->broken);
    assert(engine.match_state(101)->broken);
    assert(engine.check_consistency().valid());
}

void test_duplicate_unknown_and_capacity_are_non_destructive() {
    LobEngine duplicate(4, 4, nullptr, 4, 2);
    seed(duplicate);
    applied(duplicate, 2, TradeEvent{
        InstrumentId{0}, std::nullopt, Side::Buy, Quantity{10},
        price(1'000'000), MatchId{500}});
    const auto duplicate_result = duplicate.apply({context(3), TradeEvent{
        InstrumentId{0}, std::nullopt, Side::Sell, Quantity{99},
        price(2'000'000), MatchId{500}}});
    assert(duplicate_result.error() == ErrorCode::DuplicateMatch);
    assert(duplicate.get_cumulative_volume("MATCH") == 10);

    LobEngine capacity(4, 4, nullptr, 4, 1);
    seed(capacity);
    applied(capacity, 2, TradeEvent{
        InstrumentId{0}, std::nullopt, Side::Buy, Quantity{10},
        price(1'000'000), MatchId{600}});
    const auto full = capacity.apply({context(3), TradeEvent{
        InstrumentId{0}, std::nullopt, Side::Buy, Quantity{20},
        price(1'100'000), MatchId{601}}});
    assert(full.status() == TransitionStatus::CapacityExhausted);
    assert(capacity.get_cumulative_volume("MATCH") == 10);
    assert(capacity.match_state(601) == nullptr);

    LobEngine unknown(4, 4, nullptr, 4, 2);
    seed(unknown);
    const auto missing = unknown.apply({context(2), BrokenTradeEvent{MatchId{999}}});
    assert(missing.error() == ErrorCode::UnknownMatch);
    assert(unknown.get_cumulative_volume("MATCH") == 0);
}

}  // namespace

int main() {
    test_matches_and_broken_trades_correct_tape_only();
    test_duplicate_unknown_and_capacity_are_non_destructive();
    std::cout << "Match registry tests passed\n";
    return 0;
}
