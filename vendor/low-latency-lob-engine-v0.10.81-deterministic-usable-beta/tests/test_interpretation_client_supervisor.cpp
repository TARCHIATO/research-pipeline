#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>

#include "core/AsyncInterpretationDeliveryFileSink.h"
#include "core/InterpretationProtocol.h"
#include "core/InterpretationReplayHistory.h"
#include "net/UnixInterpretationClientSupervisor.h"
#include "net/UnixInterpretationControlTransport.h"
#include "net/UnixInterpretationReplayTransport.h"
#include "net/UnixInterpretationTransport.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;
using namespace net;

struct Paths final {
    std::string data;
    std::string control;
    std::string replay;
};

Paths paths(const char* suffix) {
    const auto prefix = (std::filesystem::temp_directory_path() /
        ("lob-client-supervisor-" + std::to_string(::getpid()) + suffix)).string();
    return {prefix + "-data.sock", prefix + "-control.sock",
            prefix + "-replay.sock"};
}

SourceIdentity source() {
    const auto session = SessionId::from_text("SUPERVIS01");
    assert(session);
    return {FeedId{5}, ChannelId{9}, *session, TradingDay{20260910}};
}

InterpretationEvent event(std::uint64_t sequence) {
    InterpretationEvent value{};
    value.record_type = static_cast<std::uint8_t>(InterpretationRecordType::Quality);
    value.event_type = 0xff;
    value.flags = static_cast<std::uint32_t>(InterpretationEventFlag::QualityRecord);
    const auto identity = source();
    value.feed_id = identity.feed_id;
    value.channel_id = identity.channel_id;
    value.session_id = identity.session_id;
    value.trading_day = identity.trading_day;
    value.feed_sequence = sequence;
    value.kinetic_sequence = sequence;
    value.validity = value.validity_before = value.validity_after =
        static_cast<std::uint8_t>(StateValidity::Valid);
    value.commit_succeeded = 1;
    return value;
}

bool wait_for(const auto& predicate) {
    for (std::size_t attempt = 0; attempt != 1000; ++attempt) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

std::vector<std::uint8_t> encoded_event(std::uint64_t sequence) {
    const auto encoded = ProtocolCodec::encode_event(event(sequence));
    assert(encoded);
    return *encoded;
}

void publish_snapshot(UnixInterpretationPublisher& publisher,
                      std::uint64_t sequence) {
    InterpretationSnapshotHeader header{};
    header.source = source();
    header.last_feed_sequence = FeedSequence{sequence};
    header.last_kinetic_sequence = sequence;
    header.validity = StateValidity::Valid;
    const auto encoded = ProtocolCodec::encode_snapshot_header(header);
    assert(encoded && publisher.publish(*encoded));
    assert(publisher.publish(ProtocolCodec::encode_snapshot_end()));
}

void test_failed_generation_reconnects_through_fresh_snapshot() {
    const auto socket_paths = paths("-cycle");
    UnixInterpretationPublisher publisher({socket_paths.data});
    UnixInterpretationControlServer control({socket_paths.control});
    UnixInterpretationReplayServer replay({socket_paths.replay});
    assert(publisher.open() && control.open() && replay.open());

    InterpretationReplayHistory history({8, 64u * 1024u});
    std::atomic_bool stop{false};
    std::atomic_bool service_ok{true};
    std::atomic_bool require_resync{false};
    std::atomic_uint64_t pings{0};
    const auto provider = [&](std::uint64_t sequence) {
        return history.range_after(sequence);
    };
    const auto handler = [&](const InterpretationControlRequest& request)
        -> std::optional<InterpretationControlResponse> {
        InterpretationControlResponse response{};
        response.request_id = request.request_id;
        response.server_kinetic_sequence = 2;
        if (request.kind == ControlRequestKind::Acknowledge)
            response.acknowledged_kinetic_sequence =
                request.last_kinetic_sequence;
        if (request.kind == ControlRequestKind::Ping) {
            pings.fetch_add(1, std::memory_order_relaxed);
            response.resync_required =
                require_resync.load(std::memory_order_acquire);
        }
        return response;
    };
    std::thread services([&] {
        while (!stop.load(std::memory_order_acquire)) {
            if (!control.service(handler) || !replay.service(provider)) {
                service_ok.store(false, std::memory_order_release);
                return;
            }
            std::this_thread::yield();
        }
    });

    const auto delivery_path = socket_paths.data + "-delivery.bin";
    std::filesystem::remove(delivery_path);
    AsyncInterpretationDeliveryFileSink::Config delivery_config;
    delivery_config.path = delivery_path;
    delivery_config.queue = {16, 16};
    delivery_config.file.maximum_transaction_records = 16;
    delivery_config.sync_mode = DeliveryFileSyncMode::None;
    AsyncInterpretationDeliveryFileSink delivery_sink(delivery_config);
    assert(delivery_sink.ready());
    UnixInterpretationClientSupervisor::Config config;
    config.client.data_path = socket_paths.data;
    config.client.control_path = socket_paths.control;
    config.client.replay_path = socket_paths.replay;
    config.client.request_timeout_ms = 3000;
    config.client.decoder.delivery_sink = &delivery_sink;
    config.reconnect = {3, 10, 20, 100};
    config.heartbeat_interval_ns = 10;
    config.heartbeat_timeout_ms = 3000;
    UnixInterpretationClientSupervisor supervisor(config);
    const auto started = supervisor.start(0);
    assert(started.connect_attempted && started.connected && !started.terminal);
    assert(supervisor.lifecycle_status().generation == 1);
    assert(publisher.service() && publisher.client_connected());

    publish_snapshot(publisher, 0);
    auto tick = supervisor.tick(1, 1000);
    assert(tick.polled && tick.session.snapshot_completed &&
           tick.session.acknowledged);
    assert(supervisor.client().recovery_status().state == RecoveryState::Live);
    assert(supervisor.ready());
    assert(publisher.publish(encoded_event(1)));
    tick = supervisor.tick(2, 1000);
    assert(tick.polled && tick.session.stream.frames_accepted == 1);

    tick = supervisor.tick(10, 0);
    assert(tick.heartbeat_attempted && tick.heartbeat && tick.polled);
    assert(supervisor.liveness_status().last_heartbeat_ns == 10);
    assert(supervisor.liveness_status().last_server_kinetic_sequence == 2);
    assert(pings.load(std::memory_order_relaxed) == 1);

    publisher.close();
    tick = supervisor.tick(11, 1000);
    assert(tick.disconnected && !tick.terminal);
    assert(!supervisor.ready());
    assert(tick.lifecycle.due_ns == 21);
    assert(supervisor.lifecycle_status().state == ReconnectState::Backoff);

    assert(publisher.open());
    tick = supervisor.tick(20, 0);
    assert(!tick.connect_attempted && !tick.terminal);
    tick = supervisor.tick(21, 0);
    assert(tick.connect_attempted && tick.connected);
    assert(supervisor.lifecycle_status().generation == 2);
    assert(publisher.service() && publisher.client_connected());

    publish_snapshot(publisher, 1);
    tick = supervisor.tick(22, 1000);
    assert(tick.polled && tick.session.snapshot_completed &&
           tick.session.acknowledged);
    assert(publisher.publish(encoded_event(2)));
    tick = supervisor.tick(23, 1000);
    assert(tick.polled && tick.session.stream.frames_accepted == 1);
    assert(supervisor.client().consumer_status().last_kinetic_sequence == 2);
    assert(wait_for([&] { return delivery_sink.persisted_records() == 6; }));

    const auto aggregate = supervisor.stats();
    assert(aggregate.connection_attempts == 2);
    assert(aggregate.connections == 2);
    assert(aggregate.disconnects == 1);
    assert(aggregate.recovery.snapshots_completed == 2);
    assert(aggregate.recovery.acknowledgements == 2);
    assert(aggregate.recovery.heartbeat_requests == 1);
    assert(aggregate.recovery.heartbeat_successes == 1);

    require_resync.store(true, std::memory_order_release);
    tick = supervisor.tick(31, 0);
    assert(tick.heartbeat_attempted && !tick.heartbeat);
    assert(tick.heartbeat.error ==
           UnixRecoveryClientError::ProducerResynchronizationRequired);
    assert(tick.disconnected && !tick.terminal);
    assert(supervisor.lifecycle_status().state == ReconnectState::Backoff);

    const auto after_liveness_loss = supervisor.stats();
    assert(after_liveness_loss.disconnects == 2);
    assert(after_liveness_loss.recovery.heartbeat_requests == 2);
    assert(after_liveness_loss.recovery.heartbeat_successes == 1);
    assert(after_liveness_loss.recovery.heartbeat_failures == 1);
    std::ostringstream metrics;
    supervisor.render_prometheus(metrics);
    assert(metrics.str().find("lob_interpretation_client_up 0") !=
           std::string::npos);
    assert(metrics.str().find("lob_interpretation_client_ready 0") !=
           std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_queue_capacity 16") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_active_segment_records 6") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_active_segment_bytes ") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_rotation_failures_total 0") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_rotations_total 0") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_transaction_active 0") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_catalog_segments 0") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_delivery_catalog_capacity_remaining 0") !=
        std::string::npos);
    assert(metrics.str().find(
        "lob_interpretation_client_heartbeat_failures_total 1") !=
        std::string::npos);

    supervisor.stop();
    assert(delivery_sink.status().closed);
    const auto delivery_scan =
        InterpretationDeliveryFileScanner::scan(delivery_path);
    assert(delivery_scan.status == DeliveryFileScanStatus::Complete);
    assert(delivery_scan.record_count == 6);
    assert(delivery_scan.transaction_count == 2);
    assert(delivery_scan.last_kinetic_sequence == 2);
    stop.store(true, std::memory_order_release);
    services.join();
    assert(service_ok.load(std::memory_order_acquire));
    publisher.close();
    control.close();
    replay.close();
    std::filesystem::remove(delivery_path);
}

void test_connect_budget_becomes_terminal() {
    const auto socket_paths = paths("-missing");
    UnixInterpretationClientSupervisor::Config config;
    config.client.data_path = socket_paths.data;
    config.client.control_path = socket_paths.control;
    config.client.replay_path = socket_paths.replay;
    config.reconnect = {2, 10, 20, 100};
    UnixInterpretationClientSupervisor supervisor(config);

    auto result = supervisor.start(0);
    assert(result.connect_attempted && !result.connected && !result.terminal);
    result = supervisor.tick(9, 0);
    assert(!result.connect_attempted);
    result = supervisor.tick(10, 0);
    assert(result.connect_attempted && result.terminal);
    assert(result.error ==
           UnixInterpretationSupervisorError::ReconnectExhausted);
    assert(supervisor.lifecycle_status().state == ReconnectState::Exhausted);
    assert(supervisor.stats().connect_failures == 2);
    assert(supervisor.stats().terminal_failures == 1);
}

}  // namespace

int main() {
    test_failed_generation_reconnects_through_fresh_snapshot();
    test_connect_budget_becomes_terminal();
    return 0;
}
