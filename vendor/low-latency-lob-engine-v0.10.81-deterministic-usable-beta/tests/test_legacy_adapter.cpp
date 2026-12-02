#include <cassert>
#include <cstring>
#include <iostream>
#include <variant>

#include "adapters/legacy/LegacySyntheticItchAdapter.h"
#include "core/LobEngine.h"
#include "protocol/ItchMessages.h"
#include "protocol/StockDirectory.h"
#include "utils/Endian.h"

namespace {

using namespace lob::domain;
using lob::adapters::legacy::LegacySyntheticItchAdapter;

constexpr auto session = SessionId::from_text("0123456789");

SourceContext context(uint64_t sequence) {
    return {{FeedId{1}, ChannelId{3}, *session, TradingDay{20260813}},
            FeedSequence{sequence}, ExchangeTimestamp{0},
            CaptureTimestamp{999}, std::nullopt};
}

StockDirectoryMsg directory_message() {
    StockDirectoryMsg message{};
    message.msg_type = 'R';
    message.stock_locate = bswap_32(7);
    message.timestamp = bswap_64(100);
    std::memcpy(message.stock, "TEST    ", 8);
    message.round_lot_size = bswap_32(100);
    message.trading_state = 'T';
    return message;
}

AddOrderMsg add_message(uint32_t locate = 7) {
    AddOrderMsg message{};
    message.msg_type = 'A';
    message.stock_locate = bswap_32(locate);
    message.timestamp = bswap_64(200);
    message.order_id = bswap_64(42);
    message.buy_sell_indicator = 'B';
    message.shares = bswap_32(250);
    std::memcpy(message.stock, "TEST    ", 8);
    message.price = bswap_32(1'250'000);
    return message;
}

void test_decode_is_separate_from_mutation() {
    protocol::StockDirectory directory;
    LegacySyntheticItchAdapter adapter(directory);
    LobEngine engine(32, 64);

    const auto directory_wire = directory_message();
    auto outcome = adapter.decode_message(
        reinterpret_cast<const uint8_t*>(&directory_wire), sizeof(directory_wire),
        context(1));
    assert(std::holds_alternative<NormalizedEvent>(outcome));
    assert(std::get<NormalizedEvent>(outcome).kind() == EventKind::InstrumentDirectory);
    assert(engine.instrument_count() == 0);
    assert(engine.apply(std::get<NormalizedEvent>(outcome)).status() ==
           TransitionStatus::Applied);

    const auto add_wire = add_message();
    outcome = adapter.decode_message(reinterpret_cast<const uint8_t*>(&add_wire),
                                     sizeof(add_wire), context(2));
    const auto& event = std::get<NormalizedEvent>(outcome);
    assert(event.kind() == EventKind::AddOrder);
    assert(event.context.exchange_timestamp.value() == 200);
    assert(event.context.capture_timestamp->value() == 999);
    assert(engine.get_order_shares(42) == 0);
    assert(engine.apply(event).status() == TransitionStatus::Applied);
    assert(engine.get_order_shares(42) == 250);
}

void test_unknown_locate_is_structured_failure() {
    protocol::StockDirectory directory;
    LegacySyntheticItchAdapter adapter(directory);
    const auto add_wire = add_message(99);
    const auto outcome = adapter.decode_message(
        reinterpret_cast<const uint8_t*>(&add_wire), sizeof(add_wire), context(1));
    const auto& failure = std::get<ProcessingError>(outcome);
    assert(failure.code == ErrorCode::UnknownInstrument);
    assert(failure.classification == ErrorClass::StateThreatening);
    assert(failure.order_id == OrderId{42});
    assert(directory.unknown_instrument_warnings() == 1);
}

void test_exact_length_and_unknown_type_policy() {
    protocol::StockDirectory directory;
    LegacySyntheticItchAdapter adapter(directory);
    auto message = directory_message();
    auto outcome = adapter.decode_message(reinterpret_cast<const uint8_t*>(&message),
                                          sizeof(message) - 1, context(1));
    assert(std::get<ProcessingError>(outcome).code == ErrorCode::InvalidMessageLength);

    const uint8_t unknown[2] = {'Z', 0};
    outcome = adapter.decode_message(unknown, sizeof(unknown), context(2));
    assert(std::get<ProcessingError>(outcome).classification ==
           ErrorClass::ExpectedCondition);
}

}  // namespace

int main() {
    test_decode_is_separate_from_mutation();
    test_unknown_locate_is_structured_failure();
    test_exact_length_and_unknown_type_policy();
    std::cout << "Legacy adapter tests passed\n";
    return 0;
}
