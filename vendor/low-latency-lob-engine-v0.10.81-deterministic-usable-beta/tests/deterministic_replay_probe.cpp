#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cstdint>
#include <iostream>
#include <optional>
#include <vector>

#include "core/LobEngine.h"

namespace {

using namespace lob::domain;

SourceContext context(std::uint64_t sequence) {
    const auto session = SessionId::from_text("BETAGATE01");
    assert(session);
    return {{FeedId{17}, ChannelId{29}, *session, TradingDay{20261008}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 1'000},
            std::nullopt, std::nullopt};
}

std::vector<NormalizedEvent> history() {
    const auto symbol = Symbol::from("BETA");
    const auto bid = Price::from(12'500, 4);
    const auto ask = Price::from(12'600, 4);
    const auto participant = ParticipantCode::from("MMID");
    const auto halt_reason = ReasonCode::from("NEWS");
    assert(symbol && bid && ask && participant && halt_reason);
    return {
        {context(1), InstrumentDirectoryEvent{
            InstrumentId{0}, VenueInstrumentId{101}, *symbol, 4,
            Quantity{100}}},
        {context(2), AddOrderEvent{
            InstrumentId{0}, OrderId{UINT64_C(0xfffffffffffffff0)},
            Side::Buy, Quantity{1'000}, *bid, std::nullopt}},
        {context(3), AddOrderEvent{
            InstrumentId{0}, OrderId{UINT64_C(0x8000000000000001)},
            Side::Sell, Quantity{750}, *ask, *participant}},
        {context(4), CancelOrderEvent{
            OrderId{UINT64_C(0xfffffffffffffff0)}, Quantity{125}}},
        {context(5), ReplaceOrderEvent{
            OrderId{UINT64_C(0x8000000000000001)}, OrderId{77},
            Quantity{700}, *ask}},
        {context(6), TradeEvent{
            InstrumentId{0}, std::nullopt, Side::Sell, Quantity{50}, *ask,
            MatchId{9001}}},
        {context(7), TradingStatusEvent{
            InstrumentId{0}, TradingStatus::Halted, *halt_reason}},
    };
}

core::StateDigest replay() {
    LobEngine engine(32, 64);
    for (const auto& event : history())
        assert(engine.apply(event).status() == TransitionStatus::Applied);
    assert(engine.check_consistency().valid());
    const auto digest = engine.state_digest();
    assert(digest);
    return *digest;
}

}  // namespace

int main() {
    const auto first = replay();
    const auto second = replay();
    assert(first == second);
    assert(first.hex() ==
           "35fb86c0c9cc2e849d59dc079a5816d4361b6f293cc30b8c2426a270f8d96bdd");
    std::cout << "schema=deterministic-replay-probe-v1\n"
              << "events=7\n"
              << "state_sha256=" << first.hex() << '\n';
    return 0;
}
