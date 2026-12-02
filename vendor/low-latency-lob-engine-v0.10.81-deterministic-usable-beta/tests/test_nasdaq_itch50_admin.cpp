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
std::array<std::uint8_t, Size> message(char type, std::uint16_t locate) {
    std::array<std::uint8_t, Size> bytes{};
    bytes[0] = type;
    put_be(bytes, 1, locate, 2);
    put_be(bytes, 3, 9, 2);
    put_be(bytes, 5, 123'456, 6);
    return bytes;
}

void seed_directory(NasdaqItch50Adapter& adapter) {
    auto bytes = message<39>('R', 7);
    std::memcpy(bytes.data() + 11, "TEST    ", 8);
    bytes[19] = 'Q'; bytes[20] = 'N'; put_be(bytes, 21, 100, 4);
    bytes[25] = 'N'; bytes[26] = 'C'; bytes[27] = ' '; bytes[28] = ' ';
    bytes[29] = 'P'; bytes[30] = 'N'; bytes[31] = 'N'; bytes[32] = '1';
    bytes[33] = 'Y'; put_be(bytes, 34, 1, 4); bytes[38] = 'N';
    assert(std::holds_alternative<NormalizedEvent>(
        adapter.decode_message(bytes.data(), bytes.size(), context())));
}

void test_instrument_administration() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto trading = message<25>('H', 7);
    std::memcpy(trading.data() + 11, "TEST    ", 8);
    trading[19] = 'P'; trading[20] = ' ';
    std::memcpy(trading.data() + 21, "LUDP", 4);
    auto outcome = adapter.decode_message(
        trading.data(), trading.size(), context(2));
    const auto& trading_event = std::get<NormalizedEvent>(outcome);
    assert(std::get<TradingStatusEvent>(trading_event.payload).status ==
           TradingStatus::Paused);
    assert(std::get<TradingStatusEvent>(trading_event.payload).reason.view() ==
           "LUDP");
    assert(directory.find(7)->trading_state == 'P');

    auto reg_sho = message<20>('Y', 7);
    std::memcpy(reg_sho.data() + 11, "TEST    ", 8);
    reg_sho[19] = '2';
    outcome = adapter.decode_message(reg_sho.data(), reg_sho.size(), context(3));
    const auto& restriction = std::get<RegulatoryStatusEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(restriction.instrument_id == InstrumentId{0});
    assert(restriction.kind == RegulatoryStatusKind::ShortSaleRestriction);
    assert(restriction.value == 2);

    auto participant = message<26>('L', 7);
    std::memcpy(participant.data() + 11, "ABCD", 4);
    std::memcpy(participant.data() + 15, "TEST    ", 8);
    participant[23] = 'Y'; participant[24] = 'P'; participant[25] = 'A';
    outcome = adapter.decode_message(
        participant.data(), participant.size(), context(4));
    const auto& position = std::get<MarketParticipantPositionEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(position.participant.view() == "ABCD");
    assert(position.primary_market_maker == PrimaryMarketMaker::Yes);
    assert(position.market_maker_mode.view() == "P");
    assert(position.participant_state.view() == "A");
}

void test_market_wide_circuit_breakers() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);

    auto levels = message<35>('V', 0);
    put_be(levels, 11, 3'900'000'000ULL, 8);
    put_be(levels, 19, 3'600'000'000ULL, 8);
    put_be(levels, 27, 3'300'000'000ULL, 8);
    auto outcome = adapter.decode_message(levels.data(), levels.size(), context());
    const auto& thresholds = std::get<CircuitBreakerThresholdEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(thresholds.level_one.mantissa() == 3'900'000'000LL);
    assert(thresholds.level_one.scale() == 8);

    auto status = message<12>('W', 0);
    status[11] = '2';
    outcome = adapter.decode_message(status.data(), status.size(), context(2));
    const auto& breach = std::get<RegulatoryStatusEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(!breach.instrument_id.has_value());
    assert(breach.kind == RegulatoryStatusKind::MarketWideCircuitBreaker);
    assert(breach.value == 2);
}

void test_rejected_values_and_identity() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto trading = message<25>('H', 7);
    std::memcpy(trading.data() + 11, "OTHER   ", 8);
    trading[19] = 'T'; trading[20] = ' ';
    std::memcpy(trading.data() + 21, "    ", 4);
    auto outcome = adapter.decode_message(
        trading.data(), trading.size(), context());
    assert(std::get<ProcessingError>(outcome).code == ErrorCode::InvalidFieldValue);

    auto unknown = message<20>('Y', 8);
    std::memcpy(unknown.data() + 11, "MISS    ", 8);
    unknown[19] = '0';
    outcome = adapter.decode_message(unknown.data(), unknown.size(), context());
    assert(std::get<ProcessingError>(outcome).code == ErrorCode::UnknownInstrument);

    auto status = message<12>('W', 0);
    status[11] = '4';
    outcome = adapter.decode_message(status.data(), status.size(), context());
    assert(std::get<ProcessingError>(outcome).code == ErrorCode::InvalidFieldValue);
}

}  // namespace

int main() {
    test_instrument_administration();
    test_market_wide_circuit_breakers();
    test_rejected_values_and_identity();
    std::cout << "Nasdaq ITCH 5.0 administration tests passed\n";
    return 0;
}
