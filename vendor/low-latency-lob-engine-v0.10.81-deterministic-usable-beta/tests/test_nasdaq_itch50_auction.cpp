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
    put_be(bytes, 3, 10, 2);
    put_be(bytes, 5, 500'000, 6);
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

void test_ipo_and_luld() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto ipo = message<28>('K', 0);
    std::memcpy(ipo.data() + 11, "TEST    ", 8);
    put_be(ipo, 19, 34'200, 4);
    ipo[23] = 'A';
    put_be(ipo, 24, 250'000, 4);
    auto outcome = adapter.decode_message(ipo.data(), ipo.size(), context(2));
    const auto& quoting = std::get<IpoQuotingPeriodEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(quoting.instrument_id == InstrumentId{0});
    assert(quoting.release_seconds_since_midnight == 34'200);
    assert(quoting.qualifier == IpoReleaseQualifier::Anticipated);
    assert(quoting.ipo_price.mantissa() == 250'000);

    auto collar = message<35>('J', 7);
    std::memcpy(collar.data() + 11, "TEST    ", 8);
    put_be(collar, 19, 250'000, 4);
    put_be(collar, 23, 275'000, 4);
    put_be(collar, 27, 225'000, 4);
    put_be(collar, 31, 2, 4);
    outcome = adapter.decode_message(collar.data(), collar.size(), context(3));
    const auto& auction = std::get<AuctionCollarEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(auction.upper_price.mantissa() == 275'000);
    assert(auction.lower_price.mantissa() == 225'000);
    assert(auction.extension_number == 2);
}

void test_operational_halt_and_direct_listing() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto halt = message<21>('h', 7);
    std::memcpy(halt.data() + 11, "TEST    ", 8);
    halt[19] = 'Q'; halt[20] = 'H';
    auto outcome = adapter.decode_message(halt.data(), halt.size(), context(2));
    const auto& operational = std::get<OperationalHaltEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(operational.market_code.view() == "Q");
    assert(operational.status == OperationalStatus::Halted);

    auto listing = message<48>('O', 7);
    std::memcpy(listing.data() + 11, "TEST    ", 8);
    listing[19] = 'Y';
    put_be(listing, 20, 160'000, 4);
    put_be(listing, 24, 240'000, 4);
    put_be(listing, 28, 200'000, 4);
    put_be(listing, 32, 50'000'000'000ULL, 8);
    put_be(listing, 40, 180'000, 4);
    put_be(listing, 44, 220'000, 4);
    outcome = adapter.decode_message(listing.data(), listing.size(), context(3));
    const auto& discovery = std::get<DirectListingPriceDiscoveryEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(discovery.open_eligible);
    assert(discovery.near_execution_time.value() == 50'000'000'000ULL);
    assert(discovery.upper_price_range_collar.mantissa() == 220'000);
}

void test_auction_semantic_rejections() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto canceled = message<28>('K', 0);
    std::memcpy(canceled.data() + 11, "TEST    ", 8);
    put_be(canceled, 19, 1, 4);
    canceled[23] = 'C';
    const auto outcome = adapter.decode_message(
        canceled.data(), canceled.size(), context());
    assert(std::get<ProcessingError>(outcome).code == ErrorCode::InvalidFieldValue);

    auto halt = message<21>('h', 7);
    std::memcpy(halt.data() + 11, "TEST    ", 8);
    halt[19] = 'Z'; halt[20] = 'H';
    assert(std::get<ProcessingError>(adapter.decode_message(
        halt.data(), halt.size(), context())).classification ==
        ErrorClass::StateThreatening);
}

}  // namespace

int main() {
    test_ipo_and_luld();
    test_operational_halt_and_direct_listing();
    test_auction_semantic_rejections();
    std::cout << "Nasdaq ITCH 5.0 auction/status tests passed\n";
    return 0;
}
