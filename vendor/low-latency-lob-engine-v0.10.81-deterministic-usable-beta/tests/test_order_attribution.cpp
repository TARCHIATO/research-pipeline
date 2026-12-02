#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>

#include "core/BookSnapshot.h"
#include "core/LobEngine.h"

namespace {

using namespace lob::domain;

SourceContext context(uint64_t sequence) {
    const auto session = SessionId::from_text("ATTRIB0001");
    assert(session);
    return {{FeedId{1}, ChannelId{1}, *session, TradingDay{20260814}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence},
            std::nullopt, std::nullopt};
}

void test_attribution_survives_replace() {
    LobEngine engine(4, 4);
    const NormalizedEvent directory{context(1), InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{7}, *Symbol::from("ATTR"), 4,
        Quantity{100}}};
    assert(engine.apply(directory).status() == TransitionStatus::Applied);

    const NormalizedEvent add{context(2), AddOrderEvent{
        InstrumentId{0}, OrderId{UINT64_MAX}, Side::Buy, Quantity{100},
        *Price::from(1'000'000, 4), ParticipantCode::from("ABCD")}};
    assert(engine.apply(add).status() == TransitionStatus::Applied);
    assert(engine.get_order_participant(UINT64_MAX) == "ABCD");

    const auto before_replace = engine.state_digest();
    const NormalizedEvent replace{context(3), ReplaceOrderEvent{
        OrderId{UINT64_MAX}, OrderId{9'000'000'000ULL}, Quantity{125},
        *Price::from(1'010'000, 4)}};
    assert(engine.apply(replace).status() == TransitionStatus::Applied);
    assert(engine.get_order_participant(UINT64_MAX).empty());
    assert(engine.get_order_participant(9'000'000'000ULL) == "ABCD");
    assert(before_replace && engine.state_digest() != before_replace);
    assert(engine.check_consistency().valid());
}

void test_attribution_snapshot_round_trip() {
    const auto path = std::filesystem::temp_directory_path() /
                      "lob-attribution.snapshot";
    LobEngine before(4, 4);
    uint64_t ticker = 0;
    constexpr char symbol[8] = {'S', 'N', 'A', 'P', ' ', ' ', ' ', ' '};
    std::memcpy(&ticker, symbol, sizeof(ticker));
    std::array<char, 8> participant{};
    participant[0] = 'M'; participant[1] = 'P';
    participant[2] = 'I'; participant[3] = 'D';
    assert(before.restore_instrument({0, ticker, 'T', 0, 0}));
    assert(before.restore_order({42, 1'000'000, 100, 0, 'B', participant}));
    assert(core::BookSnapshotFile::write(path.string(), before, 77));

    LobEngine after(4, 4);
    uint64_t sequence = 0;
    assert(core::BookSnapshotFile::restore(path.string(), after, sequence));
    assert(sequence == 77);
    assert(after.get_order_participant(42) == "MPID");
    assert(after.check_consistency().valid());
    std::filesystem::remove(path);
}

}  // namespace

int main() {
    test_attribution_survives_replace();
    test_attribution_snapshot_round_trip();
    std::cout << "Order attribution tests passed\n";
    return 0;
}
