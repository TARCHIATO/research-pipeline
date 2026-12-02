#include "core/InterpretationExport.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>

namespace {

using namespace lob::domain;

SourceContext context(std::uint64_t sequence) {
    const auto session = SessionId::from_text("TESTSESS01");
    assert(session);
    return {{FeedId{7}, ChannelId{3}, *session, TradingDay{20260830}},
            FeedSequence{sequence}, ExchangeTimestamp{sequence * 100},
            CaptureTimestamp{sequence * 1'000}, ReceiveTimestamp{sequence * 2'000},
            VenueInstrumentId{7}, VenueTrackingNumber{1}};
}

struct Writer final : core::InterpretationSnapshotWriter {
    bool began = false;
    bool ended = false;
    bool aborted = false;
    core::InterpretationSnapshotHeader header{};
    std::vector<core::InterpretationInstrument> instruments;
    std::vector<core::InterpretationOrder> orders;

    bool begin(const core::InterpretationSnapshotHeader& value) noexcept override {
        began = true;
        header = value;
        return true;
    }
    bool write_instrument(
        const core::InterpretationInstrument& value) noexcept override {
        instruments.push_back(value);
        return true;
    }
    bool write_order(const core::InterpretationOrder& value) noexcept override {
        orders.push_back(value);
        return true;
    }
    bool end() noexcept override {
        ended = true;
        return true;
    }
    void abort() noexcept override { aborted = true; }
};

void test_event_order_and_provenance() {
    LobEngine engine(32, 32);
    protocol::StockDirectory directory;
    core::InterpretationExportGate gate({true, 8, 2, true, true, true});

    const auto symbol = Symbol::from("TEST");
    const auto price = Price::from(123450, 4);
    assert(symbol && price);
    const NormalizedEvent directory_event{
        context(1), InstrumentDirectoryEvent{
            InstrumentId{0}, VenueInstrumentId{7}, *symbol, 4, Quantity{100}}};
    assert(engine.apply(directory_event).status() == TransitionStatus::Applied);
    assert(gate.publish_applied(directory_event, engine.validity()));
    assert(directory.register_instrument(7, "TEST    ", 100, 'T') != nullptr);

    const NormalizedEvent session_event{
        context(2), SessionEvent{SessionEventCode::StartOfMarketHours}};
    assert(engine.apply(session_event).status() == TransitionStatus::Applied);
    assert(gate.publish_applied(session_event, engine.validity()));

    const NormalizedEvent add{
        context(3), AddOrderEvent{InstrumentId{0}, OrderId{42}, Side::Buy,
                                  Quantity{100}, *price, std::nullopt}};
    assert(engine.apply(add).status() == TransitionStatus::Applied);
    assert(gate.publish_applied(add, engine.validity()));

    const auto previous = engine.order_view(42);
    const NormalizedEvent cancel{
        context(4), CancelOrderEvent{OrderId{42}, Quantity{25}}};
    assert(engine.apply(cancel).status() == TransitionStatus::Applied);
    assert(gate.publish_applied(cancel, engine.validity(), previous));

    Writer writer;
    assert(gate.export_snapshot(engine, directory, writer));
    assert(writer.began && writer.ended && !writer.aborted);
    assert(writer.header.source.feed_id == FeedId{7});
    assert(writer.header.last_feed_sequence == FeedSequence{4});
    assert(writer.header.instrument_count == 1);
    assert(writer.header.active_order_count == 1);
    assert(writer.instruments.size() == 1 && writer.orders.size() == 1);
    assert(writer.instruments[0].venue_instrument_id == 7);
    assert(writer.orders[0].order_id == 42);
    assert(writer.orders[0].quantity == 75);
    assert(writer.orders[0].price_ticks == 123450);
    assert(writer.orders[0].side == 1);

    core::InterpretationEvent output{};
    assert(gate.try_consume(output));
    assert(output.feed_sequence == 1 && output.event_type ==
           static_cast<std::uint8_t>(EventKind::InstrumentDirectory));
    assert(output.kinetic_sequence == 1);
    assert(output.record_type == static_cast<std::uint8_t>(
        core::InterpretationRecordType::NormalizedEvent));
    assert(output.commit_succeeded == 0 &&
           output.validity_before == output.validity_after);
    assert((output.flags & static_cast<std::uint32_t>(
        core::InterpretationEventFlag::HasNormalizedEvent)) != 0);
    assert((output.flags & static_cast<std::uint32_t>(
        core::InterpretationEventFlag::HasVenueInstrument)) != 0);
    bool saw_snapshot_ready = false;
    while (gate.try_consume(output)) {
        saw_snapshot_ready = saw_snapshot_ready ||
            (output.control_kind == static_cast<std::uint8_t>(
                core::InterpretationControlKind::SnapshotReady));
    }
    assert(saw_snapshot_ready);
    assert(gate.status().events_exported == 5);
    assert(gate.status().snapshot_feed_sequence == 4);
}

void test_quality_control_and_journal_metadata() {
    core::InterpretationExportGate gate({true, 16, 2, true, false, true,
                                        true, true});
    const auto event = NormalizedEvent{
        context(8), CancelOrderEvent{OrderId{42}, Quantity{3}}};
    const auto rejected = TransitionResult::rejected(
        StateValidity::Valid, ErrorCode::UnknownOrder);
    assert(gate.publish_transition(event, rejected, false, 99));

    const ProcessingError error{
        context(9), ErrorCode::MalformedFrame, ErrorClass::RecoverableAnomaly,
        ErrorScope::Message, std::nullopt, std::nullopt, std::nullopt,
        StateValidity::Valid, StateValidity::Recovering};
    const auto recovery = TransitionResult::recovery_required(
        StateValidity::Valid, ErrorCode::MalformedFrame);
    assert(gate.publish_processing_error(error, recovery));
    assert(gate.publish_control(
        core::InterpretationControlKind::GapDetected, context(10),
        StateValidity::Valid, StateValidity::Recovering,
        ErrorCode::ForwardSequenceGap));

    core::InterpretationEvent output{};
    assert(gate.try_consume(output));
    assert(output.kinetic_sequence == 1 &&
           output.transition_status ==
               static_cast<std::uint8_t>(TransitionStatus::Rejected) &&
           output.journal_sequence == 99 &&
           output.commit_succeeded == 0);
    assert(gate.try_consume(output));
    assert(output.record_type == static_cast<std::uint8_t>(
        core::InterpretationRecordType::Quality) &&
           output.error_code ==
               static_cast<std::uint16_t>(ErrorCode::MalformedFrame));
    assert(gate.try_consume(output));
    assert(output.record_type == static_cast<std::uint8_t>(
        core::InterpretationRecordType::Control) &&
           output.control_kind == static_cast<std::uint8_t>(
               core::InterpretationControlKind::GapDetected));
    const auto status = gate.status();
    assert(status.last_kinetic_sequence == 3 &&
           status.last_journal_sequence == 99 &&
           status.last_consumer_latency_ns != 0);
}

void test_overflow_emergency_control() {
    core::InterpretationExportGate gate({true, 2, 2, true, false, true,
                                        false, true});
    const auto make_event = [](std::uint64_t sequence) {
        const auto symbol = Symbol::from("TEST");
        return NormalizedEvent{
            context(sequence), InstrumentDirectoryEvent{
                InstrumentId{0}, VenueInstrumentId{7}, *symbol, 4, Quantity{100}}};
    };
    assert(gate.publish_applied(make_event(1), StateValidity::Initializing));
    assert(gate.publish_applied(make_event(2), StateValidity::Initializing));
    assert(!gate.publish_applied(make_event(3), StateValidity::Initializing));
    core::InterpretationEvent output{};
    assert(gate.try_consume(output));
    assert(output.feed_sequence == 1);
    assert(gate.try_consume(output));
    assert(output.feed_sequence == 2);
    assert(gate.try_consume(output));
    assert(output.record_type == static_cast<std::uint8_t>(
        core::InterpretationRecordType::Control));
    assert(output.control_kind == static_cast<std::uint8_t>(
        core::InterpretationControlKind::ExportOverflow));
    assert((output.flags & static_cast<std::uint32_t>(
        core::InterpretationEventFlag::ResyncRequired)) != 0);
}

void test_reset_requires_complete_source_identity() {
    core::InterpretationExportGate gate({true, 8, 2, true, false, true});
    const auto symbol = Symbol::from("TEST");
    assert(symbol);
    const auto event = NormalizedEvent{
        context(7), InstrumentDirectoryEvent{
            InstrumentId{0}, VenueInstrumentId{7}, *symbol, 4, Quantity{100}}};
    assert(gate.publish_applied(event, StateValidity::Initializing));

    core::InterpretationEvent output{};
    assert(gate.try_consume(output));
    core::InterpretationSnapshotHeader snapshot{};
    snapshot.source = event.context.source;
    snapshot.last_feed_sequence = event.context.feed_sequence;

    auto wrong_source = snapshot;
    wrong_source.source.channel_id = ChannelId{9};
    assert(!gate.reset_after_snapshot(wrong_source));
    assert(gate.reset_after_snapshot(snapshot));
}

void test_overflow_is_sticky_and_fail_closed() {
    core::InterpretationExportGate gate({true, 2, 2, true, false, true});
    const auto symbol = Symbol::from("TEST");
    assert(symbol);
    const auto make_event = [](std::uint64_t sequence) {
        const auto symbol = Symbol::from("TEST");
        return NormalizedEvent{
            context(sequence), InstrumentDirectoryEvent{
                InstrumentId{0}, VenueInstrumentId{7}, *symbol, 4, Quantity{100}}};
    };
    assert(gate.publish_applied(make_event(1), StateValidity::Initializing));
    assert(gate.publish_applied(make_event(2), StateValidity::Initializing));
    assert(!gate.publish_applied(make_event(3), StateValidity::Initializing));
    const auto status = gate.status();
    assert(status.compromised && status.resync_required);
    assert(status.overflow_count == 1);
    assert(gate.publish_applied(make_event(4), StateValidity::Initializing) == false);
    gate.request_resynchronization();
    assert(gate.status().resync_requests == 1);
}

}  // namespace

int main() {
    test_event_order_and_provenance();
    test_quality_control_and_journal_metadata();
    test_overflow_emergency_control();
    test_reset_requires_complete_source_identity();
    test_overflow_is_sticky_and_fail_closed();
    return 0;
}
