#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "core/InterpretationProtocol.h"
#include "core/InterpretationStreamDecoder.h"
#include "net/UnixInterpretationTransport.h"

namespace {

using namespace core;
using namespace core::interpretation;
using namespace lob::domain;

class RecordingSink final : public InterpretationDeliverySink {
public:
    bool begin_snapshot(const InterpretationSnapshotHeader&) noexcept override {
        ++snapshot_begins;
        return accept;
    }
    bool snapshot_instrument(const InterpretationInstrument&) noexcept override {
        return accept;
    }
    bool snapshot_order(const InterpretationOrder&) noexcept override {
        return accept;
    }
    bool commit_snapshot() noexcept override {
        ++snapshot_commits;
        return accept;
    }
    void abort_snapshot() noexcept override { ++snapshot_aborts; }
    bool begin_replay(const InterpretationControlResponse&) noexcept override {
        return accept;
    }
    bool replay_event(const InterpretationEvent&) noexcept override {
        return accept;
    }
    bool commit_replay() noexcept override { return accept; }
    void abort_replay() noexcept override {}
    bool live_event(const InterpretationEvent& value) noexcept override {
        live_sequences.push_back(value.kinetic_sequence);
        return accept;
    }
    void close() noexcept override {}

    bool accept = true;
    std::uint64_t snapshot_begins = 0;
    std::uint64_t snapshot_commits = 0;
    std::uint64_t snapshot_aborts = 0;
    std::vector<std::uint64_t> live_sequences;
};

SourceIdentity source() {
    const auto session = SessionId::from_text("TRANSPORT1");
    assert(session);
    return {FeedId{3}, ChannelId{4}, *session, TradingDay{20260905}};
}

InterpretationEvent event(std::uint64_t sequence) {
    InterpretationEvent value{};
    value.record_type = static_cast<std::uint8_t>(InterpretationRecordType::Control);
    value.control_kind = static_cast<std::uint8_t>(InterpretationControlKind::GapRecovered);
    value.event_type = 0xfe;
    value.flags = static_cast<std::uint32_t>(InterpretationEventFlag::ControlRecord);
    const auto identity = source();
    value.feed_id = identity.feed_id;
    value.channel_id = identity.channel_id;
    value.session_id = identity.session_id;
    value.trading_day = identity.trading_day;
    value.feed_sequence = sequence;
    value.kinetic_sequence = sequence;
    value.validity_before = static_cast<std::uint8_t>(StateValidity::Valid);
    value.validity_after = value.validity_before;
    value.validity = value.validity_after;
    return value;
}

InterpretationSnapshotHeader header() {
    InterpretationSnapshotHeader value{};
    value.source = source();
    value.last_feed_sequence = FeedSequence{10};
    value.last_kinetic_sequence = 0;
    value.validity = StateValidity::Valid;
    return value;
}

std::vector<std::uint8_t> encoded_event(std::uint64_t sequence) {
    const auto bytes = ProtocolCodec::encode_event(event(sequence));
    assert(bytes);
    return *bytes;
}

std::string socket_path(const char* suffix) {
    return "/tmp/lob-interpretation-" + std::to_string(::getpid()) +
           "-" + suffix + ".sock";
}

void test_stream_handles_partial_and_rejected_frames() {
    RecordingSink sink;
    InterpretationStreamDecoder::Config config;
    config.consumer.require_snapshot_before_events = false;
    config.delivery_sink = &sink;
    InterpretationStreamDecoder decoder(config);
    const auto bytes = encoded_event(1);
    auto first = decoder.push(std::span<const std::uint8_t>{bytes.data(), 5});
    assert(first.frames_decoded == 0 && first.bytes_buffered == 5);
    auto second = decoder.push(std::span<const std::uint8_t>{
        bytes.data() + 5, bytes.size() - 5});
    assert(second.frames_accepted == 1 && second.bytes_buffered == 0);
    assert((sink.live_sequences == std::vector<std::uint64_t>{1}));

    auto duplicate = decoder.push(bytes);
    assert(duplicate.frames_decoded == 1 && duplicate.frames_rejected == 1);
    assert(duplicate.error == StreamError::None && duplicate.bytes_buffered == 0);
    assert(sink.live_sequences.size() == 1);

    sink.accept = false;
    const auto rejected = decoder.push(encoded_event(2));
    assert(rejected.error == StreamError::DeliveryRejected);
    assert(rejected.fatal && rejected.resync_required);
    assert(decoder.delivery().status().state == DeliveryState::Failed);
    assert(decoder.consumer().state() == ConsumerState::ResyncRequired);
}

void test_unix_round_trip() {
    const auto path = socket_path("roundtrip");
    ::unlink(path.c_str());
    net::UnixInterpretationPublisher::Config publisher_config;
    publisher_config.path = path;
    publisher_config.socket_mode = 0600;
    net::UnixInterpretationPublisher publisher(publisher_config);
    assert(publisher.open());
    struct stat socket_stat{};
    assert(::stat(path.c_str(), &socket_stat) == 0);
    assert((socket_stat.st_mode & 0777) == 0600);

    net::UnixInterpretationClient::Config client_config;
    client_config.path = path;
    net::UnixInterpretationClient client(client_config);
    assert(client.connect());
    assert(publisher.service());
    assert(publisher.client_connected());

    const auto snapshot = ProtocolCodec::encode_snapshot_header(header());
    const auto end = ProtocolCodec::encode_snapshot_end();
    const auto live = encoded_event(1);
    assert(snapshot);
    assert(publisher.publish(*snapshot));
    assert(client.poll(100).frames_accepted == 1);
    assert(publisher.publish(end));
    assert(client.poll(100).frames_accepted == 1);
    assert(client.decoder().consumer().state() == ConsumerState::Live);
    assert(publisher.publish(live));
    assert(client.poll(100).frames_accepted == 1);
    assert(client.decoder().consumer().status().last_kinetic_sequence == 1);
    assert(publisher.stats().frames_queued == 3);
    assert(publisher.stats().frames_sent == 3);

    client.close();
    publisher.close();
    assert(::access(path.c_str(), F_OK) != 0);
}

void test_backpressure_disconnects_client() {
    const auto path = socket_path("backpressure");
    ::unlink(path.c_str());
    const auto bytes = encoded_event(1);
    net::UnixInterpretationPublisher::Config config;
    config.path = path;
    config.maximum_pending_bytes = bytes.size() - 1;
    net::UnixInterpretationPublisher publisher(config);
    assert(publisher.open());
    net::UnixInterpretationClient::Config client_config;
    client_config.path = path;
    net::UnixInterpretationClient client(client_config);
    assert(client.connect());
    assert(publisher.service());
    assert(publisher.client_connected());
    assert(!publisher.publish(bytes));
    assert(!publisher.client_connected());
    assert(publisher.last_error_code() == net::UnixTransportError::Backpressure);
    assert(publisher.stats().backpressure_disconnects == 1);
}

void test_invalid_path_is_rejected() {
    net::UnixInterpretationPublisher::Config config;
    config.path.assign(256, 'x');
    net::UnixInterpretationPublisher publisher(config);
    assert(!publisher.open());
    assert(publisher.last_error_code() == net::UnixTransportError::InvalidPath);
}

}  // namespace

int main() {
    test_stream_handles_partial_and_rejected_frames();
    test_unix_round_trip();
    test_backpressure_disconnects_client();
    test_invalid_path_is_rejected();
    std::cout << "Interpretation transport tests passed\n";
    return 0;
}
