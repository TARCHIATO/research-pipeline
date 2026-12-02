#include <atomic>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <unistd.h>

#include <sys/stat.h>

#include "core/InterpretationReplayHistory.h"
#include "core/InterpretationConsumer.h"
#include "net/UnixInterpretationReplayTransport.h"

namespace {

using namespace core::interpretation;

core::InterpretationEvent event(std::uint64_t sequence) {
    core::InterpretationEvent value{};
    value.kinetic_sequence = sequence;
    value.record_type = static_cast<std::uint8_t>(core::InterpretationRecordType::Quality);
    value.event_type = 0xff;
    value.validity = value.validity_before = value.validity_after = 0;
    value.flags = static_cast<std::uint32_t>(core::InterpretationEventFlag::QualityRecord);
    value.commit_succeeded = 1;
    return value;
}

std::string socket_path() {
    return "/tmp/lob-engine-replay-" + std::to_string(::getpid()) + ".sock";
}

std::optional<net::UnixInterpretationReplayResult> request_once(
    const std::string& path, std::uint64_t last_sequence) {
    net::UnixInterpretationReplayClient client({path, 1024u * 1024u});
    if (!client.connect()) return std::nullopt;
    InterpretationControlRequest request{};
    request.request_id = last_sequence + 1;
    request.kind = ControlRequestKind::RequestReplay;
    request.last_kinetic_sequence = last_sequence;
    return client.request(request, 3000);
}

void drive_request(
    net::UnixInterpretationReplayServer& server,
    const net::UnixInterpretationReplayServer::Provider& provider,
    const std::string& path, std::uint64_t last_sequence,
    std::optional<net::UnixInterpretationReplayResult>& result) {
    std::atomic_bool done = false;
    std::thread client([&] {
        result = request_once(path, last_sequence);
        done.store(true, std::memory_order_release);
    });
    for (std::size_t attempt = 0; attempt < 100000 &&
                                  !done.load(std::memory_order_acquire); ++attempt) {
        assert(server.service(provider));
        std::this_thread::yield();
    }
    client.join();
}

void test_replay_transaction() {
    const auto path = socket_path();
    (void)::unlink(path.c_str());
    InterpretationReplayHistory history({8, 4096});
    assert(history.append(event(1)));
    assert(history.append(event(2)));

    net::UnixInterpretationReplayServer server({path, 0600, 1024u * 1024u,
                                                ProtocolCodec::maximum_frame_size});
    assert(server.open());
    struct stat socket_stat {};
    assert(::stat(path.c_str(), &socket_stat) == 0);
    assert((socket_stat.st_mode & 0777) == 0600);
    const auto provider = [&](std::uint64_t last_sequence)
        -> ReplayHistoryRangeResult {
        return history.range_after(last_sequence);
    };

    std::optional<net::UnixInterpretationReplayResult> result;
    drive_request(server, provider, path, 0, result);
    assert(result.has_value());
    assert(result->response.status == ControlResponseStatus::ReplayAvailable);
    assert(result->response.replay_first_sequence == 1);
    assert(result->response.replay_last_sequence == 2);
    assert(result->response.replay_frame_count == 2);
    assert(result->frames.size() == 2);
    for (std::size_t index = 0; index < result->frames.size(); ++index) {
        const auto decoded = ProtocolCodec::decode_one(result->frames[index]);
        assert(decoded && decoded.type == FrameType::Event && decoded.payload);
        assert(std::get<core::InterpretationEvent>(*decoded.payload).kinetic_sequence ==
               index + 1);
    }
    assert(server.stats().requests_received == 1);
    assert(server.stats().batches_served == 1);
    assert(server.stats().frames_queued == 2);
    assert(server.stats().frames_sent == 2);
    assert(server.stats().responses_sent == 1);

    InterpretationConsumer::Config consumer_config;
    consumer_config.require_snapshot_before_events = false;
    InterpretationConsumer consumer(consumer_config);
    const auto recovered = consumer.apply_replay(
        1, result->response, result->frames);
    assert(recovered.recovered && recovered.frames_applied == 2);
    assert(consumer.state() == ConsumerState::Live);
    const auto next = ProtocolCodec::encode_event(event(3));
    assert(next && consumer.consume(*next).accepted);
    assert(consumer.status().last_kinetic_sequence == 3);

    result.reset();
    drive_request(server, provider, path, 99, result);
    assert(result.has_value());
    assert(result->response.status == ControlResponseStatus::ReplayUnavailable);
    assert(result->response.replay_unavailable_reason ==
           ReplayUnavailableReason::AheadOfWindow);
    assert(result->frames.empty());
    assert(server.stats().unavailable_requests == 1);
    server.close();
    assert(!std::filesystem::exists(path));
}

void test_bounds() {
    const auto path = socket_path();
    net::UnixInterpretationReplayServer too_small({path, 0600, 8, 1024});
    assert(!too_small.open());
    assert(too_small.last_error_code() == net::UnixReplayError::Backpressure);

    net::UnixInterpretationReplayClient invalid({"", 1024});
    assert(!invalid.connect());
    assert(invalid.last_error_code() == net::UnixReplayError::InvalidPath);
}

}  // namespace

int main() {
    test_replay_transaction();
    test_bounds();
    std::cout << "Unix interpretation replay transport tests passed\n";
    return 0;
}
