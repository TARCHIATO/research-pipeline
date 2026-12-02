#include <cassert>
#include <cstdint>
#include <iostream>
#include <string_view>
#include <vector>

#include "core/LobEngine.h"
#include "utils/Sha256.h"

namespace {

using namespace lob::domain;

std::string hex(const lob::utils::Sha256::Digest& digest) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result(digest.size() * 2, '0');
    for (std::size_t index = 0; index < digest.size(); ++index) {
        result[index * 2] = digits[digest[index] >> 4];
        result[index * 2 + 1] = digits[digest[index] & 0x0f];
    }
    return result;
}

void test_sha256_known_answers() {
    lob::utils::Sha256 empty;
    assert(hex(empty.finish()) ==
           "e3b0c44298fc1c149afbf4c8996fb924"
           "27ae41e4649b934ca495991b7852b855");

    lob::utils::Sha256 abc;
    constexpr std::string_view text = "abc";
    abc.update(text.data(), text.size());
    assert(hex(abc.finish()) ==
           "ba7816bf8f01cfea414140de5dae2223"
           "b00361a396177a9cb410ff61f20015ad");

    lob::utils::Sha256 split;
    split.update("a", 1);
    split.update("bc", 2);
    assert(split.finish() == abc.finish());

    lob::utils::Sha256 multi_block;
    constexpr std::string_view long_text =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    multi_block.update(long_text.data(), long_text.size());
    assert(hex(multi_block.finish()) ==
           "248d6a61d20638b8e5c026930c3e6039"
           "a33ce45964ff2167f6ecedd419db06c1");
}

void populate(LobEngine& engine, bool temporary_history = false) {
    constexpr char symbol[8] = {'D', 'I', 'G', 'E', 'S', 'T', ' ', ' '};
    if (temporary_history) {
        engine.on_add_order(999, 'S', 1, symbol, 2'000'000);
        engine.on_order_delete(999);
    }
    engine.on_add_order(UINT64_MAX, 'B', 100, symbol, 1'250'000);
    engine.on_add_order(9'000'000'000ULL, 'B', 200, symbol, 1'250'000);
    engine.on_add_order(7, 'S', 300, symbol, 1'260'000);
}

void test_digest_is_pointer_and_bucket_independent() {
    LobEngine first(8, 8);
    LobEngine second(8, 8);
    populate(first);
    populate(second, true);

    const auto first_digest = first.state_digest();
    const auto second_digest = second.state_digest();
    assert(first_digest && second_digest);
    assert(*first_digest == *second_digest);
    assert(first_digest->hex().size() == 64);
}

void test_digest_includes_fifo_and_quantities() {
    constexpr char symbol[8] = {'D', 'I', 'G', 'E', 'S', 'T', ' ', ' '};
    LobEngine first(8, 8);
    LobEngine reversed(8, 8);
    first.on_add_order(1, 'B', 100, symbol, 1'250'000);
    first.on_add_order(2, 'B', 100, symbol, 1'250'000);
    reversed.on_add_order(2, 'B', 100, symbol, 1'250'000);
    reversed.on_add_order(1, 'B', 100, symbol, 1'250'000);
    assert(first.state_digest() != reversed.state_digest());

    const auto before = first.state_digest();
    first.on_order_cancel(1, 25);
    const auto after = first.state_digest();
    assert(before && after && *before != *after);
}

void test_digest_includes_instrument_and_tape_state() {
    constexpr char symbol[8] = {'D', 'I', 'G', 'E', 'S', 'T', ' ', ' '};
    LobEngine engine(8, 8);
    populate(engine);
    const auto before = engine.state_digest();
    engine.on_trading_state_change(symbol, 'H');
    const auto halted = engine.state_digest();
    assert(before && halted && *before != *halted);
    engine.on_trade(symbol, 0, 'B', 50, 1'270'000, 42);
    const auto traded = engine.state_digest();
    assert(traded && *halted != *traded);
}

SourceContext context(uint64_t sequence) {
    const auto session = SessionId::from_text("0123456789");
    assert(session);
    return {{FeedId{1}, ChannelId{1}, *session, TradingDay{20260814}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 100},
            std::nullopt, std::nullopt};
}

std::vector<NormalizedEvent> replay_events() {
    std::vector<NormalizedEvent> events;
    events.push_back({context(1), InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{7}, *Symbol::from("REPLAY"), 4,
        Quantity{100}}});
    events.push_back({context(2), AddOrderEvent{
        InstrumentId{0}, OrderId{UINT64_MAX}, Side::Buy, Quantity{100},
        *Price::from(1'250'000, 4), std::nullopt}});
    events.push_back({context(3), AddOrderEvent{
        InstrumentId{0}, OrderId{9'000'000'000ULL}, Side::Buy, Quantity{200},
        *Price::from(1'250'000, 4), std::nullopt}});
    events.push_back({context(4), CancelOrderEvent{
        OrderId{9'000'000'000ULL}, Quantity{25}}});
    events.push_back({context(5), ReplaceOrderEvent{
        OrderId{UINT64_MAX}, OrderId{8'000'000'000ULL}, Quantity{125},
        *Price::from(1'250'000, 4)}});
    events.push_back({context(6), AddOrderEvent{
        InstrumentId{0}, OrderId{17}, Side::Sell, Quantity{50},
        *Price::from(1'260'000, 4), std::nullopt}});
    return events;
}

void test_snapshot_free_normalized_replay_is_deterministic() {
    LobEngine first(8, 8);
    LobEngine second(8, 8);
    const auto events = replay_events();
    for (const auto& event : events) {
        assert(first.apply(event).status() == TransitionStatus::Applied);
        assert(second.apply(event).status() == TransitionStatus::Applied);
    }
    const auto first_digest = first.state_digest();
    const auto second_digest = second.state_digest();
    assert(first_digest && second_digest && *first_digest == *second_digest);
    assert(first.check_consistency().valid());
    assert(second.check_consistency().valid());
}

}  // namespace

int main() {
    test_sha256_known_answers();
    test_digest_is_pointer_and_bucket_independent();
    test_digest_includes_fifo_and_quantities();
    test_digest_includes_instrument_and_tape_state();
    test_snapshot_free_normalized_replay_is_deterministic();
    std::cout << "State digest tests passed\n";
    return 0;
}
