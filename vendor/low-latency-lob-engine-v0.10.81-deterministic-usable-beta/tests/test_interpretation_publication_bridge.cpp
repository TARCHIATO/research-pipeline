#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "core/InterpretationPublicationBridge.h"

namespace {

using namespace core;
using namespace lob::domain;

SourceContext context(std::uint64_t sequence) {
    const auto session = SessionId::from_text("BRIDGE0001");
    assert(session);
    return {{FeedId{8}, ChannelId{5}, *session, TradingDay{20260905}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 100},
            CaptureTimestamp{sequence * 1'000}, ReceiveTimestamp{sequence * 2'000},
            VenueInstrumentId{9}, VenueTrackingNumber{1}};
}

std::string socket_path() {
    return "/tmp/lob-interpretation-bridge-" +
           std::to_string(::getpid()) + ".sock";
}

void poll_snapshot(net::UnixInterpretationClient& client,
                   std::size_t expected_frames) {
    std::size_t accepted = 0;
    for (int attempt = 0; attempt != 8 && accepted < expected_frames; ++attempt) {
        const auto result = client.poll(100);
        assert(!result.fatal);
        accepted += result.frames_accepted;
    }
    assert(accepted == expected_frames);
}

void test_gate_snapshot_and_live_bridge() {
    const auto path = socket_path();
    ::unlink(path.c_str());

    LobEngine engine(64, 64);
    protocol::StockDirectory directory;
    core::InterpretationExportGate gate({true, 16, 2, true, true, true});

    const auto symbol = Symbol::from("BRIDGE");
    const auto price = Price::from(12500, 4);
    assert(symbol && price);
    const NormalizedEvent directory_event{
        context(1), InstrumentDirectoryEvent{
            InstrumentId{0}, VenueInstrumentId{9}, *symbol, 4, Quantity{100}}};
    assert(engine.apply(directory_event).status() == TransitionStatus::Applied);
    assert(directory.register_instrument(9, "BRIDGE  ", 100, 'T') != nullptr);
    assert(gate.publish_applied(directory_event, engine.validity()));

    const NormalizedEvent session_event{
        context(2), SessionEvent{SessionEventCode::StartOfMarketHours}};
    assert(engine.apply(session_event).status() == TransitionStatus::Applied);
    assert(gate.publish_applied(session_event, engine.validity()));

    const NormalizedEvent add{
        context(3), AddOrderEvent{InstrumentId{0}, OrderId{77}, Side::Buy,
                                  Quantity{100}, *price, std::nullopt}};
    assert(engine.apply(add).status() == TransitionStatus::Applied);
    assert(gate.publish_applied(add, engine.validity()));

    net::UnixInterpretationPublisher::Config publisher_config;
    publisher_config.path = path;
    net::UnixInterpretationPublisher publisher(publisher_config);
    assert(publisher.open());
    net::UnixInterpretationClient::Config client_config;
    client_config.path = path;
    net::UnixInterpretationClient client(client_config);
    assert(client.connect());
    core::InterpretationPublicationBridge bridge(gate, publisher);
    assert(bridge.service());
    assert(publisher.client_connected());
    assert(bridge.snapshot_required());

    assert(bridge.publish_snapshot(engine, directory));
    poll_snapshot(client, 5);
    assert(client.decoder().consumer().state() ==
           core::interpretation::ConsumerState::Live);
    assert(client.decoder().consumer().status().last_kinetic_sequence == 4);
    assert(bridge.stats().records_discarded_before_snapshot == 3);
    assert(bridge.stats().snapshot_markers_published == 1);

    const auto previous = engine.order_view(77);
    const NormalizedEvent cancel{
        context(4), CancelOrderEvent{OrderId{77}, Quantity{25}}};
    assert(engine.apply(cancel).status() == TransitionStatus::Applied);
    assert(gate.publish_applied(cancel, engine.validity(), previous));
    assert(bridge.pump_events());
    poll_snapshot(client, 1);
    assert(client.decoder().consumer().status().last_kinetic_sequence == 5);
    assert(bridge.stats().events_published == 1);

    client.close();
    publisher.close();
}

void test_replay_window_retains_unpublished_events() {
    const auto path = socket_path();
    ::unlink(path.c_str());

    LobEngine engine(32, 32);
    protocol::StockDirectory directory;
    core::InterpretationExportGate gate({true, 16, 2, true, true, true});
    const auto symbol = Symbol::from("REPLAY");
    assert(symbol);
    const NormalizedEvent directory_event{
        context(1), InstrumentDirectoryEvent{
            InstrumentId{0}, VenueInstrumentId{9}, *symbol, 4, Quantity{100}}};
    assert(engine.apply(directory_event).status() == TransitionStatus::Applied);
    assert(directory.register_instrument(9, "REPLAY  ", 100, 'T') != nullptr);
    assert(gate.publish_applied(directory_event, engine.validity()));

    net::UnixInterpretationPublisher publisher({path, 0600, 4096});
    assert(publisher.open());
    core::InterpretationPublicationBridge bridge(
        gate, publisher,
        core::InterpretationPublicationBridge::ReplayConfig{8, 4096});
    assert(bridge.service());
    assert(bridge.pump_events());
    assert(bridge.stats().events_discarded_without_client == 1);
    assert(bridge.replay_history().stats().events_retained == 1);
    const auto range = bridge.replay_history().range_after(0);
    assert(range && range.range->first_sequence == 1 &&
           range.range->last_sequence == 1 && range.range->frames.size() == 1);
    publisher.close();
}

}  // namespace

int main() {
    test_gate_snapshot_and_live_bridge();
    test_replay_window_retains_unpublished_events();
    std::cout << "Interpretation publication bridge tests passed\n";
    return 0;
}
