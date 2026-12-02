#include <array>
#include <cassert>
#include <cstdlib>
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

#include "core/BookEvent.h"
#include "core/LobEngine.h"
#include "core/SpscRingBuffer.h"
#include "net/MoldUdp64.h"
#include "net/SequenceTracker.h"
#include "protocol/ItchDecoder.h"
#include "protocol/ItchMessages.h"
#include "protocol/StockDirectory.h"

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::abort();
    }
}

struct Recovery final : net::IGapRecoveryClient {
    uint64_t calls = 0;
    uint64_t from = 0;
    uint64_t count = 0;

    bool request_replay(std::string_view, uint64_t first, uint64_t missing,
                        const net::ReplayMessageHandler&) override {
        ++calls;
        from = first;
        count = missing;
        return false;
    }
};

void test_truncated_itch_messages() {
    protocol::StockDirectory directory;
    ItchDecoder decoder(directory);
    const auto session = lob::domain::SessionId::from_text("0123456789");
    const lob::domain::SourceContext context{
        {lob::domain::FeedId{1}, lob::domain::ChannelId{1}, *session,
         lob::domain::TradingDay{20260813}},
        lob::domain::FeedSequence{1}, lob::domain::ExchangeTimestamp{0},
        std::nullopt, std::nullopt};
    constexpr char types[] = {'R','H','A','F','E','X','D','U','P','Q'};
    for (char type : types) {
        const std::array<uint8_t, 1> only_type{static_cast<uint8_t>(type)};
        const auto outcome = decoder.decode_message(only_type.data(), only_type.size(), context);
        require(std::holds_alternative<lob::domain::ProcessingError>(outcome),
                "truncated ITCH message accepted");
        require(std::get<lob::domain::ProcessingError>(outcome).code ==
                    lob::domain::ErrorCode::InvalidMessageLength,
                "truncated ITCH message misclassified");
    }

    const std::array<uint8_t, 2> unknown{{'Z', 0}};
    const auto unknown_outcome = decoder.decode_message(unknown.data(), unknown.size(), context);
    require(std::get<lob::domain::ProcessingError>(unknown_outcome).classification ==
                lob::domain::ErrorClass::ExpectedCondition,
            "unknown ITCH type was not classified as expected");
}

void test_sequence_gaps_and_duplicates() {
    Recovery recovery;
    net::SequenceTracker tracker(recovery);

    require(tracker.on_message("TEST", 10) == net::SequenceEvent::IN_ORDER, "first sequence not accepted");
    require(tracker.on_message("TEST", 12) == net::SequenceEvent::GAP_DETECTED, "gap not detected");
    require(tracker.on_message("TEST", 11) == net::SequenceEvent::DUPLICATE, "stale sequence not rejected");
    require(recovery.calls == 1 && recovery.from == 11 && recovery.count == 1, "bad recovery request");
    require(tracker.stats().gaps == 1, "gap counter incorrect");
    require(tracker.stats().duplicates == 1, "duplicate counter incorrect");
}

void test_mold_truncation() {
    std::array<uint8_t, net::mold_header_size + 2> packet{};
    require(lob::wire::write_u16(packet, net::mold_count_offset, 1),
            "could not encode Mold message count");
    require(lob::wire::write_u16(packet, net::mold_header_size, 5),
            "could not encode Mold message length");
    bool called = false;
    require(!net::for_each_mold_message(packet.data(), packet.size(),
        [&](const net::MoldMessageView&) { called = true; }), "truncated Mold packet accepted");
    require(!called, "handler called for truncated Mold message");
}

void test_publication_ring_overflow_contract() {
    SpscRingBuffer<BookEvent, 4> ring;
    BookEvent event{};
    require(ring.try_push(event), "ring first push failed");
    require(ring.try_push(event), "ring second push failed");
    require(ring.try_push(event), "ring third push failed");
    require(!ring.try_push(event), "ring overflow was not reported");
    BookEvent out{};
    require(ring.try_pop(out), "ring pop failed");
    require(ring.try_push(event), "ring did not recover after pop");
}

void test_instance_ownership_isolation() {
    auto first_channel = std::make_unique<core::PublicationChannel>();
    auto second_channel = std::make_unique<core::PublicationChannel>();
    auto first_engine = std::make_unique<LobEngine>(32, 64, first_channel.get());
    auto second_engine = std::make_unique<LobEngine>(32, 64, second_channel.get());
    const auto session = lob::domain::SessionId::from_text("SESSION001");
    const lob::domain::NormalizedEvent market_open{
        {{lob::domain::FeedId{1}, lob::domain::ChannelId{1}, *session,
          lob::domain::TradingDay{20260815}},
         lob::domain::FeedSequence{1}, lob::domain::ExchangeTimestamp{1},
         std::nullopt, std::nullopt},
        lob::domain::SessionEvent{
            lob::domain::SessionEventCode::StartOfMarketHours}};
    require(first_engine->apply(market_open).status() ==
                lob::domain::TransitionStatus::Applied,
            "first engine did not open its publication session");
    require(second_engine->apply(market_open).status() ==
                lob::domain::TransitionStatus::Applied,
            "second engine did not open its publication session");
    constexpr char first_symbol[8] = {'A','A','A',' ',' ',' ',' ',' '};
    constexpr char second_symbol[8] = {'B','B','B',' ',' ',' ',' ',' '};

    first_engine->on_add_order(101, 'B', 10, first_symbol, 1000);
    second_engine->on_add_order(202, 'S', 20, second_symbol, 2000);

    BookEvent first_event{};
    BookEvent second_event{};
    require(first_channel->try_consume(first_event), "first channel received no event");
    require(second_channel->try_consume(second_event), "second channel received no event");
    require(first_event.order_id == 101 && second_event.order_id == 202,
            "publication channels leaked events between engines");
    require(first_channel->size_approx() == 0 && second_channel->size_approx() == 0,
            "publication channels contain unexpected cross-instance events");

    auto first_directory = std::make_unique<protocol::StockDirectory>();
    auto second_directory = std::make_unique<protocol::StockDirectory>();
    first_directory->register_instrument(7, first_symbol, 100, 'T');
    require(first_directory->find(7) != nullptr, "first directory lost instrument");
    require(second_directory->find(7) == nullptr,
            "instrument directory state leaked between instances");
}

}

int main() {
    test_truncated_itch_messages();
    test_sequence_gaps_and_duplicates();
    test_mold_truncation();
    test_publication_ring_overflow_contract();
    test_instance_ownership_isolation();
    std::cout << "RELIABILITY TESTS PASSED\n";
    return 0;
}
