#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <variant>

#include "adapters/nasdaq/NasdaqItch50Adapter.h"
#include "protocol/StockDirectory.h"

namespace {

using namespace lob::domain;
using lob::adapters::nasdaq::NasdaqItch50Adapter;
constexpr auto session = SessionId::from_text("TESTSESS01");

SourceContext context(std::uint64_t sequence = 1) {
    return {{FeedId{1}, ChannelId{2}, *session, TradingDay{20260813}},
            FeedSequence{sequence}, ExchangeTimestamp{0}, std::nullopt,
            std::nullopt};
}

template <std::size_t Size>
void put_be(std::array<std::uint8_t, Size>& bytes, std::size_t offset,
            std::uint64_t value, std::size_t width) {
    for (std::size_t index = 0; index < width; ++index) {
        bytes[offset + width - 1 - index] = static_cast<std::uint8_t>(value);
        value >>= 8U;
    }
}

template <std::size_t Size>
std::array<std::uint8_t, Size> message(char type, std::uint16_t locate = 7) {
    std::array<std::uint8_t, Size> bytes{};
    bytes[0] = type;
    put_be(bytes, 1, locate, 2);
    put_be(bytes, 3, 10, 2);
    put_be(bytes, 5, 500'000, 6);
    return bytes;
}

void seed_directory(NasdaqItch50Adapter& adapter) {
    auto bytes = message<39>('R');
    std::memcpy(bytes.data() + 11, "TEST    ", 8);
    bytes[19] = 'Q'; bytes[20] = 'N'; put_be(bytes, 21, 100, 4);
    bytes[25] = 'N'; bytes[26] = 'C'; bytes[27] = ' '; bytes[28] = ' ';
    bytes[29] = 'P'; bytes[30] = 'N'; bytes[31] = 'N'; bytes[32] = '1';
    bytes[33] = 'Y'; put_be(bytes, 34, 1, 4); bytes[38] = 'N';
    assert(std::holds_alternative<NormalizedEvent>(
        adapter.decode_message(bytes.data(), bytes.size(), context())));
}

void test_trade_and_cross_trade() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto trade = message<44>('P');
    put_be(trade, 11, 0, 8);
    trade[19] = 'B';
    put_be(trade, 20, 250, 4);
    std::memcpy(trade.data() + 24, "TEST    ", 8);
    put_be(trade, 32, 1'234'500, 4);
    put_be(trade, 36, 0x0102'0304'0506'0708ULL, 8);
    auto outcome = adapter.decode_message(trade.data(), trade.size(), context(2));
    const auto& printed = std::get<TradeEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(printed.instrument_id == InstrumentId{0});
    assert(!printed.order_id.has_value());
    assert(printed.side == Side::Buy && printed.quantity == Quantity{250});
    assert(printed.price.mantissa() == 1'234'500);
    assert(printed.match_id == MatchId{0x0102'0304'0506'0708ULL});

    auto cross = message<40>('Q');
    put_be(cross, 11, 0, 8);
    std::memcpy(cross.data() + 19, "TEST    ", 8);
    put_be(cross, 27, 1'200'000, 4);
    put_be(cross, 31, 9'000'000'001ULL, 8);
    cross[39] = 'C';
    outcome = adapter.decode_message(cross.data(), cross.size(), context(3));
    const auto& crossed = std::get<CrossTradeEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(crossed.quantity == Quantity{0});
    assert(crossed.match_id == MatchId{9'000'000'001ULL});
    assert(crossed.cross_type == CrossType::Closing);
}

void test_broken_trade_and_imbalance() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto broken = message<19>('B');
    put_be(broken, 11, 9'000'000'001ULL, 8);
    auto outcome = adapter.decode_message(
        broken.data(), broken.size(), context(2));
    assert(std::get<BrokenTradeEvent>(
        std::get<NormalizedEvent>(outcome).payload).match_id ==
        MatchId{9'000'000'001ULL});

    auto imbalance = message<50>('I');
    put_be(imbalance, 11, 5'000'000'000ULL, 8);
    put_be(imbalance, 19, 4'000'000'000ULL, 8);
    imbalance[27] = 'P';
    std::memcpy(imbalance.data() + 28, "TEST    ", 8);
    put_be(imbalance, 36, 1'100'000, 4);
    put_be(imbalance, 40, 1'200'000, 4);
    put_be(imbalance, 44, 1'150'000, 4);
    imbalance[48] = 'A';
    imbalance[49] = 'C';
    outcome = adapter.decode_message(
        imbalance.data(), imbalance.size(), context(3));
    const auto& noii = std::get<ImbalanceEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(noii.paired_quantity == Quantity{5'000'000'000ULL});
    assert(noii.imbalance_quantity == Quantity{4'000'000'000ULL});
    assert(noii.side == ImbalanceSide::Paused);
    assert(noii.cross_type == CrossType::Extended);
    assert(noii.price_variation_indicator.view() == "C");
}

void test_retail_interest_mapping() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);
    constexpr std::array flags{'N', 'B', 'S', 'A'};
    constexpr std::array<std::uint32_t, 4> values{0, 1, 2, 3};
    for (std::size_t index = 0; index < flags.size(); ++index) {
        auto retail = message<20>('N');
        std::memcpy(retail.data() + 11, "TEST    ", 8);
        retail[19] = flags[index];
        const auto outcome = adapter.decode_message(
            retail.data(), retail.size(), context(index + 2));
        const auto& status = std::get<RegulatoryStatusEvent>(
            std::get<NormalizedEvent>(outcome).payload);
        assert(status.instrument_id == InstrumentId{0});
        assert(status.kind == RegulatoryStatusKind::RetailPriceImprovement);
        assert(status.value == values[index]);
    }
}

void test_semantic_rejections() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto trade = message<44>('P');
    put_be(trade, 11, 42, 8); trade[19] = 'B'; put_be(trade, 20, 1, 4);
    std::memcpy(trade.data() + 24, "TEST    ", 8);
    put_be(trade, 32, 100, 4); put_be(trade, 36, 99, 8);
    auto failure = std::get<ProcessingError>(
        adapter.decode_message(trade.data(), trade.size(), context(2)));
    assert(failure.code == ErrorCode::InvalidFieldValue);
    assert(failure.order_id == OrderId{42});

    auto cross = message<40>('Q');
    std::memcpy(cross.data() + 19, "TEST    ", 8);
    put_be(cross, 27, 100, 4); put_be(cross, 31, 99, 8); cross[39] = 'A';
    assert(std::holds_alternative<ProcessingError>(adapter.decode_message(
        cross.data(), cross.size(), context(3))));

    auto imbalance = message<50>('I');
    imbalance[27] = 'N'; std::memcpy(imbalance.data() + 28, "TEST    ", 8);
    imbalance[48] = 'O'; imbalance[49] = 'Z';
    assert(std::holds_alternative<ProcessingError>(adapter.decode_message(
        imbalance.data(), imbalance.size(), context(4))));

    auto retail = message<20>('N');
    std::memcpy(retail.data() + 11, "TEST    ", 8); retail[19] = 'X';
    assert(std::holds_alternative<ProcessingError>(adapter.decode_message(
        retail.data(), retail.size(), context(5))));

    auto broken = message<19>('B', 8); put_be(broken, 11, 99, 8);
    failure = std::get<ProcessingError>(
        adapter.decode_message(broken.data(), broken.size(), context(6)));
    assert(failure.code == ErrorCode::UnknownInstrument);
}

}  // namespace

int main() {
    test_trade_and_cross_trade();
    test_broken_trade_and_imbalance();
    test_retail_interest_mapping();
    test_semantic_rejections();
    std::cout << "Nasdaq ITCH 5.0 trade/imbalance tests passed\n";
    return 0;
}
