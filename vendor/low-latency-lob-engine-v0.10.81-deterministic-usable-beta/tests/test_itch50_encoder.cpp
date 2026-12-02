#include <cassert>
#include <iostream>
#include <variant>

#include "adapters/nasdaq/NasdaqItch50Adapter.h"
#include "lob/domain/NormalizedEvent.h"
#include "protocol/StockDirectory.h"
#include "sim/Itch50Encoder.h"

namespace {

using namespace lob::domain;
constexpr auto session = SessionId::from_text("TESTSESS01");

SourceContext context(std::uint64_t sequence) {
    return {{FeedId{1}, ChannelId{1}, *session, TradingDay{20260813}},
            FeedSequence{sequence}, ExchangeTimestamp{0}, std::nullopt,
            std::nullopt};
}

template <typename Message>
NormalizedEvent decode(lob::adapters::nasdaq::NasdaqItch50Adapter& adapter,
                       const Message& message, std::uint64_t sequence) {
    const auto encoded = lob::sim::itch50::encode(message);
    assert(encoded);
    auto outcome = adapter.decode_message(encoded.bytes.data(), encoded.bytes.size(),
                                          context(sequence));
    assert(std::holds_alternative<NormalizedEvent>(outcome));
    return std::get<NormalizedEvent>(std::move(outcome));
}

void test_system_and_directory_round_trip() {
    protocol::StockDirectory directory;
    lob::adapters::nasdaq::NasdaqItch50Adapter adapter(directory);
    using namespace lob::sim::itch50;

    const auto system = decode(adapter, SystemEvent{{0, 7, 100}, 'O'}, 1);
    assert(std::get<SessionEvent>(system.payload).code ==
           SessionEventCode::StartOfMessages);

    StockDirectory stock;
    stock.header = {7, 8, 200};
    stock.stock = "TEST";
    stock.etp_flag = 'Y';
    stock.etp_leverage_factor = 3;
    const auto event = decode(adapter, stock, 2);
    const auto& decoded = std::get<InstrumentDirectoryEvent>(event.payload);
    assert(decoded.symbol.view() == "TEST");
    assert(decoded.round_lot_size == Quantity{100});
    assert(decoded.etp_flag.view() == "Y" && decoded.etp_leverage_factor == 3);
}

void test_instrument_status_round_trip() {
    protocol::StockDirectory directory;
    lob::adapters::nasdaq::NasdaqItch50Adapter adapter(directory);
    using namespace lob::sim::itch50;
    StockDirectory stock;
    stock.header = {7, 1, 100};
    stock.stock = "TEST";
    (void)decode(adapter, stock, 1);

    const auto trading = decode(adapter,
        TradingAction{{7, 2, 200}, "TEST", 'P', "LUDP"}, 2);
    assert(std::get<TradingStatusEvent>(trading.payload).status ==
           TradingStatus::Paused);
    const auto restriction = decode(adapter,
        RegShoRestriction{{7, 3, 300}, "TEST", '2'}, 3);
    assert(std::get<RegulatoryStatusEvent>(restriction.payload).value == 2);

    const auto participant = decode(adapter,
        MarketParticipantPosition{{7, 4, 400}, "ABCD", "TEST", 'Y', 'P', 'A'},
        4);
    assert(std::get<MarketParticipantPositionEvent>(participant.payload)
               .participant.view() == "ABCD");
}

void test_market_wide_round_trip() {
    protocol::StockDirectory directory;
    lob::adapters::nasdaq::NasdaqItch50Adapter adapter(directory);
    using namespace lob::sim::itch50;
    const auto levels = decode(adapter,
        MwcbDeclineLevels{{0, 1, 100}, 390'000, 360'000, 330'000}, 1);
    assert(std::get<CircuitBreakerThresholdEvent>(levels.payload)
               .level_two.mantissa() == 360'000);
    const auto status = decode(adapter, MwcbStatus{{0, 2, 200}, '2'}, 2);
    assert(std::get<RegulatoryStatusEvent>(status.payload).value == 2);
}

void test_auction_and_operational_round_trip() {
    protocol::StockDirectory directory;
    lob::adapters::nasdaq::NasdaqItch50Adapter adapter(directory);
    using namespace lob::sim::itch50;
    StockDirectory stock;
    stock.header = {7, 1, 100};
    stock.stock = "TEST";
    (void)decode(adapter, stock, 1);

    const auto ipo = decode(adapter,
        IpoQuotingPeriod{{0, 2, 200}, "TEST", 34'200, 'A', 250'000}, 2);
    assert(std::get<IpoQuotingPeriodEvent>(ipo.payload).ipo_price.mantissa() ==
           250'000);
    const auto collar = decode(adapter,
        LuldAuctionCollar{{7, 3, 300}, "TEST", 250'000, 275'000,
                          225'000, 2}, 3);
    assert(std::get<AuctionCollarEvent>(collar.payload).extension_number == 2);
    const auto halt = decode(adapter,
        OperationalHalt{{7, 4, 400}, "TEST", 'Q', 'H'}, 4);
    assert(std::get<OperationalHaltEvent>(halt.payload).status ==
           OperationalStatus::Halted);
    const auto listing = decode(adapter,
        DirectListingPriceDiscovery{{7, 5, 500}, "TEST", 'Y', 160'000,
            240'000, 200'000, 50'000'000'000ULL, 180'000, 220'000}, 5);
    assert(std::get<DirectListingPriceDiscoveryEvent>(listing.payload)
               .upper_price_range_collar.mantissa() == 220'000);
}

void test_order_lifecycle_round_trip() {
    protocol::StockDirectory directory;
    lob::adapters::nasdaq::NasdaqItch50Adapter adapter(directory);
    using namespace lob::sim::itch50;
    StockDirectory stock;
    stock.header = {7, 1, 100};
    stock.stock = "TEST";
    (void)decode(adapter, stock, 1);
    constexpr std::uint64_t order = 0x0102'0304'0506'0708ULL;

    const auto add = decode(adapter,
        AddOrder{{7, 2, 200}, order, 'B', 1'000, "TEST", 123'450}, 2);
    assert(std::get<AddOrderEvent>(add.payload).order_id == OrderId{order});
    const auto attributed = decode(adapter,
        AddOrderWithAttribution{
            {{7, 3, 300}, order + 1, 'S', 500, "TEST", 123'500}, "ABCD"}, 3);
    assert(std::get<AddOrderEvent>(attributed.payload)
               .participant->view() == "ABCD");
    const auto execution = decode(adapter,
        OrderExecuted{{7, 4, 400}, order, 100, 9'000'000'001ULL}, 4);
    assert(std::get<ExecuteOrderEvent>(execution.payload).quantity == Quantity{100});
    const auto priced = decode(adapter,
        OrderExecutedWithPrice{
            {{7, 5, 500}, order, 50, 9'000'000'002ULL}, 'N', 123'400}, 5);
    assert(!*std::get<ExecuteOrderEvent>(priced.payload).printable);
    assert(std::get<CancelOrderEvent>(decode(adapter,
        OrderCancel{{7, 6, 600}, order, 25}, 6).payload).quantity == Quantity{25});
    assert(std::get<DeleteOrderEvent>(decode(adapter,
        OrderDelete{{7, 7, 700}, order}, 7).payload).order_id == OrderId{order});
    const auto replacement = decode(adapter,
        OrderReplace{{7, 8, 800}, order, order + 2, 750, 123'600}, 8);
    assert(std::get<ReplaceOrderEvent>(replacement.payload).new_order_id ==
           OrderId{order + 2});
}

void test_trade_and_imbalance_round_trip() {
    protocol::StockDirectory directory;
    lob::adapters::nasdaq::NasdaqItch50Adapter adapter(directory);
    using namespace lob::sim::itch50;
    StockDirectory stock;
    stock.header = {7, 1, 100}; stock.stock = "TEST";
    (void)decode(adapter, stock, 1);
    assert(std::get<TradeEvent>(decode(adapter,
        NonCrossTrade{{7, 2, 200}, 'B', 100, "TEST", 123'400, 90}, 2)
        .payload).match_id == MatchId{90});
    assert(std::get<CrossTradeEvent>(decode(adapter,
        CrossTrade{{7, 3, 300}, 5'000'000'000ULL, "TEST", 123'500, 91, 'C'}, 3)
        .payload).quantity == Quantity{5'000'000'000ULL});
    assert(std::get<BrokenTradeEvent>(decode(adapter,
        BrokenTrade{{7, 4, 400}, 91}, 4).payload).match_id == MatchId{91});
    assert(std::get<ImbalanceEvent>(decode(adapter,
        NetOrderImbalance{{7, 5, 500}, 1'000, 200, 'B', "TEST", 123'000,
                          123'100, 123'200, 'A', '3'}, 5).payload)
               .price_variation_indicator.view() == "3");
    assert(std::get<RegulatoryStatusEvent>(decode(adapter,
        RetailInterest{{7, 6, 600}, "TEST", 'A'}, 6).payload).value == 3);
}

void test_encoder_rejects_invalid_fields() {
    using namespace lob::sim::itch50;
    assert(!encode(SystemEvent{{1, 0, 0}, 'O'}));
    assert(!encode(SystemEvent{{0, 0, 86'400'000'000'000ULL}, 'O'}));
    StockDirectory stock;
    stock.header.stock_locate = 7;
    stock.stock = "TOO-LONG!";
    assert(!encode(stock));
    stock.stock = "TEST";
    stock.round_lot_size = 0;
    assert(!encode(stock));
    assert(!encode(TradingAction{{7, 0, 0}, "TEST", 'Z', "    "}));
    assert(!encode(RegShoRestriction{{7, 0, 0}, "TEST", '9'}));
    assert(!encode(MarketParticipantPosition{
        {7, 0, 0}, "BAD", "TEST", 'Y', 'P', 'A'}));
    assert(!encode(MwcbDeclineLevels{
        {1, 0, 0}, 1, 2, 3}));
    assert(!encode(MwcbStatus{{0, 0, 0}, '4'}));
    assert(!encode(IpoQuotingPeriod{{0, 0, 0}, "TEST", 1, 'C', 0}));
    assert(!encode(LuldAuctionCollar{
        {7, 0, 0}, "TEST", 2'000'000'001U, 0, 0, 0}));
    assert(!encode(OperationalHalt{{7, 0, 0}, "TEST", 'Z', 'H'}));
    assert(!encode(DirectListingPriceDiscovery{
        {7, 0, 0}, "TEST", 'Y', 0, 0, 0,
        86'400'000'000'000ULL, 0, 0}));
    assert(!encode(AddOrder{{7, 0, 0}, 0, 'B', 1, "TEST", 1}));
    assert(!encode(AddOrderWithAttribution{
        {{7, 0, 0}, 1, 'B', 1, "TEST", 1}, "BAD"}));
    assert(!encode(OrderExecuted{{7, 0, 0}, 1, 1, 0}));
    assert(!encode(OrderExecutedWithPrice{
        {{7, 0, 0}, 1, 1, 1}, 'X', 1}));
    assert(!encode(OrderCancel{{7, 0, 0}, 1, 0}));
    assert(!encode(OrderDelete{{7, 0, 0}, 0}));
    assert(!encode(OrderReplace{{7, 0, 0}, 1, 1, 1, 1}));
    assert(!encode(NonCrossTrade{{7, 0, 0}, 'B', 0, "TEST", 1, 1}));
    assert(!encode(CrossTrade{{7, 0, 0}, 0, "TEST", 1, 1, 'A'}));
    assert(!encode(BrokenTrade{{7, 0, 0}, 0}));
    assert(!encode(NetOrderImbalance{
        {7, 0, 0}, 0, 0, 'X', "TEST", 0, 0, 0, 'O', ' '}));
    assert(!encode(RetailInterest{{7, 0, 0}, "TEST", 'X'}));
}

}  // namespace

int main() {
    test_system_and_directory_round_trip();
    test_instrument_status_round_trip();
    test_market_wide_round_trip();
    test_auction_and_operational_round_trip();
    test_order_lifecycle_round_trip();
    test_trade_and_imbalance_round_trip();
    test_encoder_rejects_invalid_fields();
    std::cout << "Typed Nasdaq ITCH encoder tests passed\n";
    return 0;
}
