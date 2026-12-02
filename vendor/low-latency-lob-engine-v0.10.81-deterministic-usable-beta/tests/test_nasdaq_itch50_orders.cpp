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

void test_add_orders_preserve_wire_fields() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    constexpr std::uint64_t order_id = 0x0102'0304'0506'0708ULL;
    auto add = message<36>('A');
    put_be(add, 11, order_id, 8);
    add[19] = 'B';
    put_be(add, 20, 1'250, 4);
    std::memcpy(add.data() + 24, "TEST    ", 8);
    put_be(add, 32, 1'234'500, 4);

    auto outcome = adapter.decode_message(add.data(), add.size(), context(2));
    const auto& event = std::get<NormalizedEvent>(outcome);
    const auto& order = std::get<AddOrderEvent>(event.payload);
    assert(order.instrument_id == InstrumentId{0});
    assert(order.order_id == OrderId{order_id});
    assert(order.side == Side::Buy);
    assert(order.quantity == Quantity{1'250});
    assert(order.price.mantissa() == 1'234'500 && order.price.scale() == 4);
    assert(!order.participant.has_value());
    assert(event.context.venue_instrument_id == VenueInstrumentId{7});
    assert(event.context.tracking_number == VenueTrackingNumber{10});

    auto attributed = message<40>('F');
    put_be(attributed, 11, order_id + 1, 8);
    attributed[19] = 'S';
    put_be(attributed, 20, 50, 4);
    std::memcpy(attributed.data() + 24, "TEST    ", 8);
    put_be(attributed, 32, 999'900, 4);
    std::memcpy(attributed.data() + 36, "ABCD", 4);
    outcome = adapter.decode_message(
        attributed.data(), attributed.size(), context(3));
    const auto& with_mpid = std::get<AddOrderEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(with_mpid.side == Side::Sell);
    assert(with_mpid.participant->view() == "ABCD");
}

void test_order_lifecycle_messages() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);
    constexpr std::uint64_t order_id = 9'000'000'000ULL;

    auto executed = message<31>('E');
    put_be(executed, 11, order_id, 8);
    put_be(executed, 19, 25, 4);
    put_be(executed, 23, 8'000'000'001ULL, 8);
    auto outcome = adapter.decode_message(
        executed.data(), executed.size(), context(2));
    const auto& execution = std::get<ExecuteOrderEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(execution.order_id == OrderId{order_id});
    assert(execution.quantity == Quantity{25});
    assert(execution.match_id == MatchId{8'000'000'001ULL});
    assert(!execution.execution_price && !execution.printable);

    auto priced = message<36>('C');
    put_be(priced, 11, order_id, 8);
    put_be(priced, 19, 10, 4);
    put_be(priced, 23, 8'000'000'002ULL, 8);
    priced[31] = 'N';
    put_be(priced, 32, 1'100'000, 4);
    outcome = adapter.decode_message(priced.data(), priced.size(), context(3));
    const auto& priced_execution = std::get<ExecuteOrderEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(priced_execution.execution_price->mantissa() == 1'100'000);
    assert(priced_execution.printable.has_value() &&
           !*priced_execution.printable);

    auto cancel = message<23>('X');
    put_be(cancel, 11, order_id, 8);
    put_be(cancel, 19, 5, 4);
    outcome = adapter.decode_message(cancel.data(), cancel.size(), context(4));
    const auto& canceled = std::get<CancelOrderEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(canceled.order_id == OrderId{order_id});
    assert(canceled.quantity == Quantity{5});

    auto deleted = message<19>('D');
    put_be(deleted, 11, order_id, 8);
    outcome = adapter.decode_message(deleted.data(), deleted.size(), context(5));
    assert(std::get<DeleteOrderEvent>(
        std::get<NormalizedEvent>(outcome).payload).order_id == OrderId{order_id});

    auto replaced = message<35>('U');
    put_be(replaced, 11, order_id, 8);
    put_be(replaced, 19, order_id + 1, 8);
    put_be(replaced, 27, 75, 4);
    put_be(replaced, 31, 1'250'000, 4);
    outcome = adapter.decode_message(replaced.data(), replaced.size(), context(6));
    const auto& replacement = std::get<ReplaceOrderEvent>(
        std::get<NormalizedEvent>(outcome).payload);
    assert(replacement.original_order_id == OrderId{order_id});
    assert(replacement.new_order_id == OrderId{order_id + 1});
    assert(replacement.quantity == Quantity{75});
    assert(replacement.price.mantissa() == 1'250'000);
}

void test_order_semantic_rejections() {
    protocol::StockDirectory directory;
    NasdaqItch50Adapter adapter(directory);
    seed_directory(adapter);

    auto add = message<36>('A');
    put_be(add, 11, 42, 8); add[19] = 'Z'; put_be(add, 20, 10, 4);
    std::memcpy(add.data() + 24, "TEST    ", 8); put_be(add, 32, 100, 4);
    auto failure = std::get<ProcessingError>(
        adapter.decode_message(add.data(), add.size(), context(2)));
    assert(failure.code == ErrorCode::InvalidFieldValue);
    assert(failure.order_id == OrderId{42});

    add[19] = 'B'; put_be(add, 32, 2'000'000'001ULL, 4);
    assert(std::get<ProcessingError>(adapter.decode_message(
        add.data(), add.size(), context(3))).code == ErrorCode::InvalidFieldValue);

    auto priced = message<36>('C');
    put_be(priced, 11, 42, 8); put_be(priced, 19, 1, 4);
    put_be(priced, 23, 99, 8); priced[31] = 'X'; put_be(priced, 32, 100, 4);
    assert(std::holds_alternative<ProcessingError>(adapter.decode_message(
        priced.data(), priced.size(), context(4))));

    auto replaced = message<35>('U');
    put_be(replaced, 11, 42, 8); put_be(replaced, 19, 42, 8);
    put_be(replaced, 27, 1, 4); put_be(replaced, 31, 100, 4);
    assert(std::holds_alternative<ProcessingError>(adapter.decode_message(
        replaced.data(), replaced.size(), context(5))));

    add = message<36>('A', 8);
    put_be(add, 11, 43, 8); add[19] = 'B'; put_be(add, 20, 1, 4);
    std::memcpy(add.data() + 24, "TEST    ", 8); put_be(add, 32, 100, 4);
    failure = std::get<ProcessingError>(
        adapter.decode_message(add.data(), add.size(), context(6)));
    assert(failure.code == ErrorCode::UnknownInstrument);
    assert(directory.unknown_instrument_warnings() == 1);
}

}  // namespace

int main() {
    test_add_orders_preserve_wire_fields();
    test_order_lifecycle_messages();
    test_order_semantic_rejections();
    std::cout << "Nasdaq ITCH 5.0 order-message tests passed\n";
    return 0;
}
