#include <atomic>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>

#include "core/InterpretationReplayHistory.h"
#include "net/UnixInterpretationControlTransport.h"
#include "net/UnixInterpretationRecoveryClient.h"
#include "net/UnixInterpretationReplayTransport.h"
#include "net/UnixInterpretationTransport.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;
using namespace net;

class RecordingSink final : public InterpretationDeliverySink {
public:
    bool begin_snapshot(const InterpretationSnapshotHeader&) noexcept override {
        calls.push_back("snapshot.begin");
        return true;
    }
    bool snapshot_instrument(const InterpretationInstrument&) noexcept override {
        return true;
    }
    bool snapshot_order(const InterpretationOrder&) noexcept override {
        return true;
    }
    bool commit_snapshot() noexcept override {
        calls.push_back("snapshot.commit");
        return true;
    }
    void abort_snapshot() noexcept override {
        calls.push_back("snapshot.abort");
    }
    bool begin_replay(const InterpretationControlResponse&) noexcept override {
        calls.push_back("replay.begin");
        return true;
    }
    bool replay_event(const InterpretationEvent& value) noexcept override {
        calls.push_back("replay." + std::to_string(value.kinetic_sequence));
        return true;
    }
    bool commit_replay() noexcept override {
        calls.push_back("replay.commit");
        return true;
    }
    void abort_replay() noexcept override { calls.push_back("replay.abort"); }
    bool live_event(const InterpretationEvent& value) noexcept override {
        calls.push_back("live." + std::to_string(value.kinetic_sequence));
        return true;
    }
    void close() noexcept override { calls.push_back("close"); }

    std::vector<std::string> calls;
};

struct Paths final {
    std::string data;
    std::string control;
    std::string replay;
};

Paths paths() {
    const auto prefix = (std::filesystem::temp_directory_path() /
        ("lob-recovery-client-" + std::to_string(::getpid()))).string();
    return {prefix + "-data.sock", prefix + "-control.sock",
            prefix + "-replay.sock"};
}

SourceIdentity source() {
    const auto session = SessionId::from_text("RECOVERY01");
    assert(session);
    return {FeedId{7}, ChannelId{11}, *session, TradingDay{20260908}};
}

InterpretationEvent event(std::uint64_t sequence) {
    InterpretationEvent value{};
    value.record_type = static_cast<std::uint8_t>(
        InterpretationRecordType::Quality);
    value.event_type = 0xff;
    value.flags = static_cast<std::uint32_t>(
        InterpretationEventFlag::QualityRecord);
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

std::vector<std::uint8_t> encoded_event(std::uint64_t sequence) {
    const auto encoded = ProtocolCodec::encode_event(event(sequence));
    assert(encoded);
    return *encoded;
}

InterpretationSnapshotHeader snapshot_header(std::uint64_t sequence) {
    InterpretationSnapshotHeader header{};
    header.source = source();
    header.last_feed_sequence = FeedSequence{sequence};
    header.last_kinetic_sequence = sequence;
    header.validity = StateValidity::Valid;
    return header;
}

void test_gap_replays_and_acknowledges_before_live_resume() {
    const auto socket_paths = paths();
    UnixInterpretationPublisher publisher({socket_paths.data});
    UnixInterpretationControlServer control({socket_paths.control});
    UnixInterpretationReplayServer replay({socket_paths.replay});
    assert(publisher.open());
    assert(control.open());
    assert(replay.open());

    InterpretationReplayHistory history({16, 64u * 1024u});
    history.reset_after_snapshot(1);
    assert(history.append(event(2)));
    assert(history.append(event(3)));

    std::atomic_bool stop{false};
    std::atomic_bool service_ok{true};
    std::atomic_bool allow_backlog{false};
    std::atomic_bool backlog_published{false};
    const auto provider = [&](std::uint64_t last_sequence) {
        return history.range_after(last_sequence);
    };
    const auto handler = [&](const InterpretationControlRequest& request)
        -> std::optional<InterpretationControlResponse> {
        InterpretationControlResponse response{};
        response.request_id = request.request_id;
        response.server_kinetic_sequence = 4;
        if (request.kind == ControlRequestKind::Acknowledge) {
            response.acknowledged_kinetic_sequence =
                request.last_kinetic_sequence;
            if (allow_backlog.load(std::memory_order_acquire)) {
                const bool sent = publisher.publish(encoded_event(3)) &&
                                  publisher.publish(encoded_event(4));
                service_ok.store(sent, std::memory_order_release);
                backlog_published.store(true, std::memory_order_release);
            }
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

    RecordingSink sink;
    UnixInterpretationRecoveryClient::Config config;
    config.data_path = socket_paths.data;
    config.control_path = socket_paths.control;
    config.replay_path = socket_paths.replay;
    config.decoder.consumer.require_snapshot_before_events = false;
    config.decoder.delivery_sink = &sink;
    config.request_timeout_ms = 3000;
    UnixInterpretationRecoveryClient client(config);
    assert(client.connect());
    assert(publisher.service());
    assert(publisher.client_connected());

    assert(publisher.publish(encoded_event(1)));
    const auto first = client.poll(1000);
    assert(first && first.stream.frames_accepted == 1);
    assert(client.consumer_status().last_kinetic_sequence == 1);

    // Sequence three is rejected by the live consumer. The orchestrator uses
    // the retained range [2, 3], applies it transactionally, then acknowledges
    // sequence three before it reports the poll as recovered.
    assert(publisher.publish(encoded_event(3)));
    allow_backlog.store(true, std::memory_order_release);
    const auto recovered = client.poll(1000);
    assert(recovered);
    assert(recovered.stream.resync_required);
    assert(recovered.replay_attempted && recovered.recovered);
    assert(recovered.acknowledged && !recovered.snapshot_required);
    assert(recovered.decision.action == RecoveryAction::None);
    assert(client.recovery_status().state == RecoveryState::Live);
    assert(client.consumer_status().last_kinetic_sequence == 3);
    assert(backlog_published.load(std::memory_order_acquire));

    std::uint64_t duplicate_backlog_frames = 0;
    for (std::size_t attempt = 0; attempt < 4 &&
         client.consumer_status().last_kinetic_sequence != 4; ++attempt) {
        const auto resumed = client.poll(1000);
        assert(resumed && !resumed.stream.resync_required);
        duplicate_backlog_frames += resumed.duplicate_live_frames_ignored;
    }
    assert(client.consumer_status().last_kinetic_sequence == 4);
    assert(duplicate_backlog_frames == 1);
    assert(client.stats().polls >= 3);
    assert(client.stats().replay_requests == 1);
    assert(client.stats().replay_successes == 1);
    assert(client.stats().replay_frames_applied == 2);
    assert(client.stats().acknowledgement_requests == 1);
    assert(client.stats().acknowledgements == 1);
    assert(client.stats().recovery_cycles_completed == 1);
    assert(client.stats().live_resumes == 1);
    assert(client.stats().duplicate_live_frames_ignored == 1);
    assert((sink.calls == std::vector<std::string>{
        "live.1", "replay.begin", "replay.2", "replay.3",
        "replay.commit", "live.4"}));

    client.close();
    stop.store(true, std::memory_order_release);
    services.join();
    assert(service_ok.load(std::memory_order_acquire));
    publisher.close();
    control.close();
    replay.close();
}

void test_unavailable_replay_falls_back_to_snapshot() {
    const auto socket_paths = paths();
    UnixInterpretationPublisher publisher({socket_paths.data});
    UnixInterpretationControlServer control({socket_paths.control});
    UnixInterpretationReplayServer replay({socket_paths.replay});
    assert(publisher.open());
    assert(control.open());
    assert(replay.open());

    InterpretationReplayHistory history({16, 64u * 1024u});
    history.reset_after_snapshot(3);
    assert(history.append(event(4)));

    std::atomic_bool stop{false};
    std::atomic_bool service_ok{true};
    std::atomic_bool snapshot_requested{false};
    const auto provider = [&](std::uint64_t last_sequence) {
        return history.range_after(last_sequence);
    };
    const auto handler = [&](const InterpretationControlRequest& request)
        -> std::optional<InterpretationControlResponse> {
        InterpretationControlResponse response{};
        response.request_id = request.request_id;
        response.server_kinetic_sequence = 4;
        if (request.kind == ControlRequestKind::RequestResynchronization) {
            response.status = ControlResponseStatus::ResyncRequired;
            response.resync_required = true;
            snapshot_requested.store(true, std::memory_order_release);
        } else if (request.kind == ControlRequestKind::Acknowledge) {
            response.acknowledged_kinetic_sequence =
                request.last_kinetic_sequence;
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

    UnixInterpretationRecoveryClient::Config config;
    config.data_path = socket_paths.data;
    config.control_path = socket_paths.control;
    config.replay_path = socket_paths.replay;
    config.decoder.consumer.require_snapshot_before_events = false;
    config.request_timeout_ms = 3000;
    UnixInterpretationRecoveryClient client(config);
    assert(client.connect());
    assert(publisher.service());

    assert(publisher.publish(encoded_event(1)));
    assert(client.poll(1000));
    assert(publisher.publish(encoded_event(3)));
    const auto fallback = client.poll(1000);
    assert(fallback && fallback.replay_attempted && !fallback.recovered);
    assert(fallback.snapshot_required && fallback.snapshot_requested);
    assert(snapshot_requested.load(std::memory_order_acquire));
    assert(client.recovery_status().state == RecoveryState::AwaitingSnapshot);

    const auto header = ProtocolCodec::encode_snapshot_header(snapshot_header(3));
    assert(header && publisher.publish(*header));
    assert(publisher.publish(ProtocolCodec::encode_snapshot_end()));
    bool snapshot_completed = false;
    bool acknowledged = false;
    for (std::size_t attempt = 0; attempt < 4 && !acknowledged; ++attempt) {
        const auto completion = client.poll(1000);
        assert(completion);
        snapshot_completed = snapshot_completed || completion.snapshot_completed;
        acknowledged = acknowledged || completion.acknowledged;
    }
    assert(snapshot_completed && acknowledged);
    assert(client.recovery_status().state == RecoveryState::Live);
    assert(client.consumer_status().last_kinetic_sequence == 3);

    assert(publisher.publish(encoded_event(4)));
    const auto resumed = client.poll(1000);
    assert(resumed && resumed.stream.frames_accepted == 1);
    assert(client.consumer_status().last_kinetic_sequence == 4);
    assert(client.stats().replay_requests == 1);
    assert(client.stats().replay_successes == 0);
    assert(client.stats().snapshot_fallbacks == 1);
    assert(client.stats().snapshot_requests == 1);
    assert(client.stats().snapshot_request_failures == 0);
    assert(client.stats().snapshots_completed == 1);
    assert(client.stats().recovery_cycles_completed == 1);
    assert(client.stats().live_resumes == 1);

    client.close();
    stop.store(true, std::memory_order_release);
    services.join();
    assert(service_ok.load(std::memory_order_acquire));
    publisher.close();
    control.close();
    replay.close();
}

void test_invalid_configuration_is_rejected() {
    UnixInterpretationRecoveryClient::Config config;
    config.data_path = "data";
    config.control_path = "control";
    config.request_timeout_ms = 0;
    UnixInterpretationRecoveryClient client(config);
    assert(!client.connect());
    assert(client.last_error_code() ==
           UnixRecoveryClientError::InvalidConfiguration);
}

}  // namespace

int main() {
    test_gap_replays_and_acknowledges_before_live_resume();
    test_unavailable_replay_falls_back_to_snapshot();
    test_invalid_configuration_is_rejected();
    std::cout << "Unix interpretation recovery client tests passed\n";
    return 0;
}
