#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>
#include <vector>

#include "core/LobEngine.h"
#include "core/BookSnapshot.h"
#include "core/CompleteSnapshot.h"
#include "protocol/StockDirectory.h"

namespace {

using namespace lob::domain;

SourceContext context(uint64_t sequence) {
    const auto session = SessionId::from_text("RESTORE001");
    assert(session);
    return {{FeedId{1}, ChannelId{2}, *session, TradingDay{20260821}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 1'000},
            CaptureTimestamp{sequence * 2'000}, ReceiveTimestamp{sequence * 3'000},
            VenueInstrumentId{77}, VenueTrackingNumber{9}};
}

VenueCode code(std::string_view value) {
    const auto parsed = VenueCode::from(value);
    assert(parsed);
    return *parsed;
}

Price price(int64_t mantissa, Price::Scale scale = 4) {
    const auto parsed = Price::from(mantissa, scale);
    assert(parsed);
    return *parsed;
}

void applied(LobEngine& engine, uint64_t sequence, EventPayload payload) {
    assert(engine.apply({context(sequence), payload}).status() ==
           TransitionStatus::Applied);
}

void seed_complete_state(LobEngine& engine) {
    applied(engine, 1, InstrumentDirectoryEvent{
        InstrumentId{0}, VenueInstrumentId{77}, *Symbol::from("FULL"), 4,
        Quantity{100}, code("Q"), code("N"), false, code("C"), code("AB"),
        code("P"), code("N"), code("Y"), code("1"), code("Y"), 3, code("N")});
    applied(engine, 2, SessionEvent{SessionEventCode::StartOfMarketHours});
    applied(engine, 3, TradingStatusEvent{
        InstrumentId{0}, TradingStatus::Trading, *ReasonCode::from("OPEN")});
    applied(engine, 4, RegulatoryStatusEvent{
        InstrumentId{0}, RegulatoryStatusKind::ShortSaleRestriction, 2});
    applied(engine, 5, ImbalanceEvent{
        InstrumentId{0}, Quantity{1'000}, Quantity{250}, ImbalanceSide::Buy,
        price(1'240'000), price(1'245'000), price(1'250'000),
        CrossType::Opening, code("A")});
    applied(engine, 6, ReferencePriceEvent{
        InstrumentId{0}, ReferencePriceKind::Current, price(1'250'000)});
    applied(engine, 7, IpoQuotingPeriodEvent{
        InstrumentId{0}, 34'200, IpoReleaseQualifier::Anticipated,
        price(1'200'000)});
    applied(engine, 8, AuctionCollarEvent{
        InstrumentId{0}, price(1'250'000), price(1'300'000),
        price(1'200'000), 2});
    applied(engine, 9, OperationalHaltEvent{
        InstrumentId{0}, code("Q"), OperationalStatus::Trading});
    applied(engine, 10, DirectListingPriceDiscoveryEvent{
        InstrumentId{0}, true, price(1'100'000), price(1'400'000),
        price(1'260'000), ExchangeTimestamp{50'000'000'000ULL},
        price(1'150'000), price(1'350'000)});
    applied(engine, 11, CircuitBreakerThresholdEvent{
        price(3'900'000'000LL, 8), price(3'600'000'000LL, 8),
        price(3'300'000'000LL, 8)});
    applied(engine, 12, RegulatoryStatusEvent{
        std::nullopt, RegulatoryStatusKind::MarketWideCircuitBreaker, 2});
    applied(engine, 13, MarketParticipantPositionEvent{
        InstrumentId{0}, *ParticipantCode::from("MPID"),
        PrimaryMarketMaker::Yes, code("P"), code("A")});
    applied(engine, 14, AddOrderEvent{
        InstrumentId{0}, OrderId{100}, Side::Buy, Quantity{100},
        price(1'250'000), ParticipantCode::from("MPID")});
    applied(engine, 15, AddOrderEvent{
        InstrumentId{0}, OrderId{101}, Side::Buy, Quantity{90},
        price(1'250'000), ParticipantCode::from("NEXT")});
    applied(engine, 16, ExecuteOrderEvent{
        OrderId{100}, Quantity{10}, MatchId{500}, std::nullopt, true});
    applied(engine, 17, TradeEvent{
        InstrumentId{0}, std::nullopt, Side::Sell, Quantity{25},
        price(1'270'000), MatchId{501}});
    applied(engine, 18, CrossTradeEvent{
        InstrumentId{0}, Quantity{40}, price(1'280'000), MatchId{502},
        CrossType::Closing});
    applied(engine, 19, BrokenTradeEvent{MatchId{502}});
}

bool transfer(const LobEngine& source, LobEngine& destination) {
    bool valid = true;
    source.for_each_snapshot_record(
        [&](const LobEngine::SnapshotInstrument& instrument) {
            valid = valid && destination.restore_instrument(instrument);
        },
        [&](const LobEngine::SnapshotOrder& order) {
            valid = valid && destination.restore_order(order);
        });
    for (uint16_t id = 0; valid && id < source.instrument_count(); ++id) {
        const auto* state = source.auxiliary_state(id);
        if (state) valid = destination.restore_instrument_auxiliary(id, *state);
    }
    source.for_each_participant_position(
        [&](const auto& key, const auto& state) {
            valid = valid && destination.restore_participant_position(key, state);
        });
    source.for_each_match([&](uint64_t id, const auto& state) {
        valid = valid && destination.restore_match(id, state);
    });
    valid = valid && destination.restore_market_auxiliary(
                         source.market_auxiliary_state());
    return valid && destination.restore_validity(source.validity());
}

void test_complete_state_round_trip_preserves_digest_and_context() {
    LobEngine source(16, 16, nullptr, 8, 8);
    seed_complete_state(source);
    const auto expected = source.state_digest();
    assert(expected);
    std::vector<uint64_t> exported_orders;
    source.for_each_snapshot_record([](const auto&) {}, [&](const auto& order) {
        exported_orders.push_back(order.order_id);
    });
    assert((exported_orders == std::vector<uint64_t>{100, 101}));

    LobEngine restored(16, 16, nullptr, 8, 8);
    assert(transfer(source, restored));
    assert(restored.check_consistency().valid());
    assert(restored.state_digest() == expected);
    assert(restored.get_order_shares(100) == 90);
    assert(restored.get_order_participant(101) == "NEXT");
    assert(restored.participant_position(0, "MPID")->context.feed_sequence ==
           FeedSequence{13});
    assert(restored.match_state(502)->broken);
    assert(restored.auxiliary_state(0)->direct_listing->context.feed_sequence ==
           FeedSequence{10});
}

void test_restore_rejects_invalid_or_duplicate_records() {
    LobEngine engine(4, 4, nullptr, 1, 1);
    uint64_t ticker = 0;
    std::memcpy(&ticker, "BAD     ", 8);
    assert(!engine.restore_instrument({0, ticker, 'T', 0, 0, 19, 100}));
    assert(engine.instrument_count() == 0);
    assert(engine.restore_instrument({0, ticker, 'T', 0, 0, 4, 100}));

    const auto participant = *ParticipantCode::from("ABCD");
    LobEngine::ParticipantPositionKey key{0, {'A', 'B', 'C', 'D'}};
    LobEngine::ParticipantPositionState state{context(2),
        MarketParticipantPositionEvent{InstrumentId{0}, participant,
            PrimaryMarketMaker::No, code("N"), code("A")}};
    assert(engine.restore_participant_position(key, state));
    assert(!engine.restore_participant_position(key, state));

    LobEngine::MatchState malformed{
        0, LobEngine::MatchKind::CrossTrade, 'B', true, false, false,
        0, 10, 1'000'000, 3, 3'000, 0};
    assert(!engine.restore_match(9, malformed));
    assert(!engine.restore_validity(StateValidity::Quarantined));
}

void test_stock_directory_mapping_round_trip() {
    protocol::StockDirectory source;
    source.register_instrument(200, "SECOND  ", 100, 'T');
    source.update_trading_state(5, 'H');
    source.register_instrument(100, "THIRD   ", 50, 'Q');

    std::vector<std::pair<uint32_t, protocol::InstrumentInfo>> records;
    source.for_each_known([&](uint32_t locate, const auto& info) {
        records.emplace_back(locate, info);
    });
    std::sort(records.begin(), records.end(), [](const auto& left, const auto& right) {
        return left.second.internal_instrument_id <
               right.second.internal_instrument_id;
    });

    protocol::StockDirectory restored;
    for (const auto& [locate, info] : records) {
        assert(restored.restore_instrument(locate, info));
    }
    assert(restored.known_instrument_count() == source.known_instrument_count());
    for (const auto& [locate, info] : records) {
        const auto* copy = restored.find(locate);
        assert(copy && std::memcmp(copy->ticker, info.ticker, 8) == 0);
        assert(copy->round_lot_size == info.round_lot_size);
        assert(copy->trading_state == info.trading_state);
        assert(copy->internal_instrument_id == info.internal_instrument_id);
        assert(!restored.restore_instrument(locate, info));
    }
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    assert(input);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(input.tellg()));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    assert(input);
    return bytes;
}

void write_bytes(const std::filesystem::path& path,
                 const std::vector<std::uint8_t>& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(output);
}

void test_complete_snapshot_v3_is_transactional_and_self_verifying() {
    const auto base = std::filesystem::temp_directory_path() /
                      "lob-complete-v3.snapshot";
    const auto corrupt = base.string() + ".corrupt";
    const auto legacy = base.string() + ".v2";
    LobEngine source(16, 16, nullptr, 8, 8);
    seed_complete_state(source);
    protocol::StockDirectory directory;
    const auto* registered = directory.register_instrument(
        77, "FULL    ", 100, 'T');
    assert(registered && registered->internal_instrument_id == 0);
    const auto digest = source.state_digest();
    assert(digest);

    assert(core::CompleteSnapshotFile::write(
        base.string(), source, directory, 123, 2));
    core::CompleteSnapshotLimits limits;
    limits.active_order_capacity = 16;
    limits.participant_position_capacity = 8;
    limits.match_capacity = 8;
    auto restored = core::CompleteSnapshotFile::restore(base.string(), limits);
    assert(restored && restored->journal_sequence == 123);
    assert(restored->state_digest == *digest);
    assert(restored->engine->state_digest() == digest);
    assert(restored->directory->find(77));
    assert(restored->engine->participant_position(0, "MPID")->context.feed_sequence ==
           FeedSequence{13});
    assert(restored->source && restored->source->trading_day == TradingDay{20260821});

    auto insufficient = limits;
    insufficient.active_order_capacity = 1;
    assert(!core::CompleteSnapshotFile::restore(base.string(), insufficient));
    protocol::StockDirectory inconsistent_directory;
    assert(inconsistent_directory.register_instrument(77, "FULL    ", 50, 'T'));
    assert(!core::CompleteSnapshotFile::write(
        base.string() + ".invalid", source, inconsistent_directory, 123));

    auto bytes = read_bytes(base);
    bytes[16] ^= 1;  // Journal sequence is covered by the artifact digest.
    write_bytes(corrupt, bytes);
    assert(!core::CompleteSnapshotFile::restore(corrupt, limits));
    bytes = read_bytes(base);
    bytes.back() ^= 1;
    write_bytes(corrupt, bytes);
    assert(!core::CompleteSnapshotFile::restore(corrupt, limits));
    bytes.pop_back();
    write_bytes(corrupt, bytes);
    assert(!core::CompleteSnapshotFile::restore(corrupt, limits));

    assert(core::BookSnapshotFile::write(legacy, source, 123));
    assert(!core::CompleteSnapshotFile::restore(legacy, limits));

    std::filesystem::remove(base);
    std::filesystem::remove(base.string() + ".bak.1");
    std::filesystem::remove(corrupt);
    std::filesystem::remove(legacy);
    std::filesystem::remove(base.string() + ".invalid");
}

}  // namespace

int main() {
    test_complete_state_round_trip_preserves_digest_and_context();
    test_restore_rejects_invalid_or_duplicate_records();
    test_stock_directory_mapping_round_trip();
    test_complete_snapshot_v3_is_transactional_and_self_verifying();
    std::cout << "Complete state restore tests passed\n";
    return 0;
}
