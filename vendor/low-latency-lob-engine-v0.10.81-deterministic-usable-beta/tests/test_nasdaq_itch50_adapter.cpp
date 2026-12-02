#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <variant>
#include <vector>

#include "adapters/nasdaq/NasdaqItch50Adapter.h"
#include "adapters/nasdaq/Itch50Schema.h"
#include "lob/domain/NormalizedEvent.h"
#include "protocol/StockDirectory.h"

namespace {

using namespace lob::domain;
using lob::adapters::nasdaq::NasdaqItch50Adapter;

constexpr auto session = SessionId::from_text("TESTSESS01");

SourceContext context(std::uint64_t sequence = 1) {
    return {{FeedId{1}, ChannelId{2}, *session, TradingDay{20260813}},
            FeedSequence{sequence}, ExchangeTimestamp{0},
            CaptureTimestamp{999}, std::nullopt};
}

template <std::size_t Size>
void put_be(std::array<std::uint8_t, Size>& bytes,
            std::size_t offset,
            std::uint64_t value,
            std::size_t width) {
    assert(offset + width <= bytes.size());
    for (std::size_t index = 0; index < width; ++index) {
        bytes[offset + width - 1 - index] = static_cast<std::uint8_t>(value);
        value >>= 8U;
    }
}

template <std::size_t Size>
std::array<std::uint8_t, Size> common(
    char type, std::uint16_t locate, std::uint16_t tracking,
    std::uint64_t timestamp) {
    std::array<std::uint8_t, Size> bytes{};
    bytes[0] = static_cast<std::uint8_t>(type);
    put_be(bytes, 1, locate, 2);
    put_be(bytes, 3, tracking, 2);
    put_be(bytes, 5, timestamp, 6);
    return bytes;
}

std::array<std::uint8_t, 12> system_event(
    char code, std::uint16_t locate = 0) {
    auto bytes = common<12>('S', locate, 0x1234, 1'000);
    bytes[11] = static_cast<std::uint8_t>(code);
    return bytes;
}

std::array<std::uint8_t, 39> stock_directory(
    std::uint32_t round_lot = 100) {
    auto bytes = common<39>('R', 7, 0x4567, 2'000);
    std::memcpy(bytes.data() + 11, "TEST    ", 8);
    bytes[19] = 'Q';
    bytes[20] = 'N';
    put_be(bytes, 21, round_lot, 4);
    bytes[25] = 'N';
    bytes[26] = 'C';
    bytes[27] = ' ';
    bytes[28] = ' ';
    bytes[29] = 'P';
    bytes[30] = 'N';
    bytes[31] = 'N';
    bytes[32] = '1';
    bytes[33] = 'Y';
    put_be(bytes, 34, 3, 4);
    bytes[38] = 'N';
    return bytes;
}

void test_all_system_events_and_provenance() {
    constexpr std::array<std::pair<char, SessionEventCode>, 6> cases{{
        {'O', SessionEventCode::StartOfMessages},
        {'S', SessionEventCode::StartOfSystemHours},
        {'Q', SessionEventCode::StartOfMarketHours},
        {'M', SessionEventCode::EndOfMarketHours},
        {'E', SessionEventCode::EndOfSystemHours},
        {'C', SessionEventCode::EndOfMessages},
    }};

    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    for (const auto& [wire_code, expected] : cases) {
        const auto bytes = system_event(wire_code);
        const auto outcome = adapter.decode_message(
            bytes.data(), bytes.size(), context());
        const auto& event = std::get<NormalizedEvent>(outcome);
        assert(event.kind() == EventKind::Session);
        assert(std::get<SessionEvent>(event.payload).code == expected);
        assert(event.context.exchange_timestamp.value() == 1'000);
        assert(event.context.venue_instrument_id == VenueInstrumentId{0});
        assert(event.context.tracking_number == VenueTrackingNumber{0x1234});
        assert(event.context.capture_timestamp == CaptureTimestamp{999});
    }
}

void test_complete_stock_directory() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    const auto bytes = stock_directory();
    const auto outcome = adapter.decode_message(
        bytes.data(), bytes.size(), context(2));
    const auto& event = std::get<NormalizedEvent>(outcome);
    const auto& payload = std::get<InstrumentDirectoryEvent>(event.payload);

    assert(payload.instrument_id == InstrumentId{0});
    assert(payload.venue_instrument_id == VenueInstrumentId{7});
    assert(payload.symbol.view() == "TEST");
    assert(payload.round_lot_size == Quantity{100});
    assert(payload.market_category.view() == "Q");
    assert(payload.financial_status.view() == "N");
    assert(!payload.round_lots_only);
    assert(payload.issue_classification.view() == "C");
    assert(payload.issue_subtype.view() == "  ");
    assert(payload.authenticity.view() == "P");
    assert(payload.etp_flag.view() == "Y");
    assert(payload.etp_leverage_factor == 3);
    assert(payload.inverse_indicator.view() == "N");
    assert(directory.find(7) != nullptr);
    assert(event.context.tracking_number == VenueTrackingNumber{0x4567});
}

void test_malformed_and_unknown_policy() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);

    auto system = system_event('O');
    auto outcome = adapter.decode_message(
        system.data(), system.size() - 1, context());
    assert(std::get<ProcessingError>(outcome).code ==
           ErrorCode::InvalidMessageLength);

    system[11] = 'Z';
    outcome = adapter.decode_message(system.data(), system.size(), context());
    assert(std::get<ProcessingError>(outcome).code == ErrorCode::InvalidFieldValue);

    system = system_event('O', 1);
    outcome = adapter.decode_message(system.data(), system.size(), context());
    assert(std::get<ProcessingError>(outcome).classification ==
           ErrorClass::StateThreatening);

    const std::array<std::uint8_t, 1> unknown{{'Z'}};
    outcome = adapter.decode_message(unknown.data(), unknown.size(), context());
    assert(std::get<ProcessingError>(outcome).code ==
           ErrorCode::UnsupportedMessageType);
    assert(std::get<ProcessingError>(outcome).classification ==
           ErrorClass::StateThreatening);

    auto directory_bytes = stock_directory(0);
    outcome = adapter.decode_message(
        directory_bytes.data(), directory_bytes.size(), context());
    assert(std::get<ProcessingError>(outcome).code == ErrorCode::InvalidFieldValue);
}

void test_every_known_type_rejects_one_byte_short() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    for (const auto& definition :
         lob::adapters::nasdaq::itch50::message_definitions) {
        std::vector<std::uint8_t> bytes(definition.length - 1, 0);
        bytes[0] = static_cast<std::uint8_t>(definition.type);
        const auto outcome = adapter.decode_message(
            bytes.data(), static_cast<std::uint16_t>(bytes.size()), context());
        assert(std::get<ProcessingError>(outcome).code ==
               ErrorCode::InvalidMessageLength);
    }
}

void test_directory_identity_conflict() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    auto first = stock_directory();
    assert(std::holds_alternative<NormalizedEvent>(adapter.decode_message(
        first.data(), first.size(), context(1))));

    auto conflicting = stock_directory(200);
    const auto outcome = adapter.decode_message(
        conflicting.data(), conflicting.size(), context(2));
    const auto& error = std::get<ProcessingError>(outcome);
    assert(error.classification == ErrorClass::StateThreatening);
    assert(error.instrument_id == InstrumentId{0});
}

}  // namespace

int main() {
    test_all_system_events_and_provenance();
    test_complete_stock_directory();
    test_malformed_and_unknown_policy();
    test_every_known_type_rejects_one_byte_short();
    test_directory_identity_conflict();
    std::cout << "Nasdaq ITCH 5.0 adapter foundation tests passed\n";
    return 0;
}
