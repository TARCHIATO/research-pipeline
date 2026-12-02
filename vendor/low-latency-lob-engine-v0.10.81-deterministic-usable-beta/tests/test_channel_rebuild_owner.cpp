#include <cassert>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/ChannelRebuildOwner.h"
#include "core/CompleteFeedRebuildRunner.h"
#include "sim/Itch50Encoder.h"
#include "sim/PacketEncoder.h"

namespace {

lob::sim::Bytes mold_packet(
    std::string_view session,
    std::uint64_t first_sequence,
    const std::vector<lob::sim::Bytes>& messages) {
    std::vector<lob::sim::ByteView> views;
    views.reserve(messages.size());
    for (const auto& message : messages) views.emplace_back(message);
    const auto encoded = lob::sim::encode_mold_data(
        session, first_sequence, views);
    assert(encoded);
    return encoded.bytes;
}

lob::sim::Bytes system_event(char code, std::uint16_t tracking = 1) {
    const auto encoded = lob::sim::itch50::encode(
        lob::sim::itch50::SystemEvent{{0, tracking, tracking}, code});
    assert(encoded);
    return encoded.bytes;
}

lob::sim::Bytes directory(
    std::uint16_t locate, std::string_view ticker,
    std::uint16_t tracking = 2) {
    lob::sim::itch50::StockDirectory message;
    message.header = {locate, tracking, tracking};
    message.stock = ticker;
    message.etp_flag = 'Y';
    const auto encoded = lob::sim::itch50::encode(message);
    assert(encoded);
    return encoded.bytes;
}

lob::sim::Bytes add_order(
    std::uint16_t locate, std::string_view ticker,
    std::uint64_t order_id, std::uint16_t tracking = 3) {
    lob::sim::itch50::AddOrder message;
    message.header = {locate, tracking, tracking};
    message.order_reference = order_id;
    message.side = 'B';
    message.shares = 100;
    message.stock = ticker;
    message.price = 123'450;
    const auto encoded = lob::sim::itch50::encode(message);
    assert(encoded);
    return encoded.bytes;
}

IngestionPipeline::ProfilingConfig pipeline_config(std::string session) {
    IngestionPipeline::ProfilingConfig config;
    config.adapter = IngestionPipeline::AdapterKind::NASDAQ_ITCH50;
    config.gap_policy = IngestionPipeline::GapPolicy::STOP_ON_GAP;
    config.expected_session = std::move(session);
    config.enforce_session_identity = true;
    config.print_final_report = false;
    config.report_stream = nullptr;
    return config;
}

struct Fixture final {
    Fixture()
        : engine(1'024, 1'024, &publication),
          pipeline(recovery, engine, directory, pipeline_config("SESSION001")) {}

    net::NullGapRecoveryClient recovery;
    core::PublicationChannel publication;
    LobEngine engine;
    protocol::StockDirectory directory;
    IngestionPipeline pipeline;
};

void send(IngestionPipeline& pipeline, const lob::sim::Bytes& packet) {
    assert(pipeline.process_mold_packet(packet.data(), packet.size()));
}

core::ChannelRebuildOwner make_owner(Fixture& fixture) {
    return core::ChannelRebuildOwner{
        fixture.recovery,
        pipeline_config(""),
        &fixture.publication,
        {1'024, 1'024, 0, 0},
        {1'000, 1'000'000}};
}

class FakeClock final : public core::IRebuildClock {
public:
    [[nodiscard]] std::uint64_t now_ns() noexcept override {
        return ++now_;
    }
private:
    std::uint64_t now_ = 0;
};

class VectorCursor final : public core::ICompleteFeedCursor {
public:
    VectorCursor(std::uint64_t first, std::uint64_t next,
                 std::vector<lob::sim::Bytes> packets, bool fail)
        : first_(first), next_(next), packets_(std::move(packets)),
          fail_(fail) {}

    [[nodiscard]] std::uint64_t first_sequence() const noexcept override {
        return first_;
    }
    [[nodiscard]] core::CompleteFeedReadResult read(
        core::CompleteFeedPacket& packet) noexcept override {
        if (fail_) return core::CompleteFeedReadResult::Failed;
        if (index_ == packets_.size()) {
            return core::CompleteFeedReadResult::Complete;
        }
        packet.mold_payload = packets_[index_++];
        return core::CompleteFeedReadResult::Packet;
    }
    [[nodiscard]] std::uint64_t advertised_next_sequence()
        const noexcept override { return next_; }
    [[nodiscard]] std::string_view error() const noexcept override {
        return fail_ ? "injected source failure" : std::string_view{};
    }

private:
    std::uint64_t first_;
    std::uint64_t next_;
    std::vector<lob::sim::Bytes> packets_;
    std::size_t index_ = 0;
    bool fail_;
};

class VectorSource final : public core::ICompleteFeedSource {
public:
    VectorSource(std::uint64_t first, std::uint64_t next,
                 std::vector<lob::sim::Bytes> packets, bool fail = false)
        : first_(first), next_(next), packets_(std::move(packets)),
          fail_(fail) {}

    [[nodiscard]] std::unique_ptr<core::ICompleteFeedCursor> open(
        std::string_view replacement_session) override {
        observed_session_.assign(replacement_session);
        return std::make_unique<VectorCursor>(
            first_, next_, packets_, fail_);
    }
    [[nodiscard]] const std::string& observed_session() const noexcept {
        return observed_session_;
    }

private:
    std::uint64_t first_;
    std::uint64_t next_;
    std::vector<lob::sim::Bytes> packets_;
    bool fail_;
    std::string observed_session_;
};

void test_complete_feed_runner_owns_the_control_flow() {
    Fixture fixture;
    send(fixture.pipeline, mold_packet("SESSION001", 1, {system_event('Q')}));
    send(fixture.pipeline, mold_packet("SESSION002", 50, {system_event('O')}));
    auto owner = make_owner(fixture);
    VectorSource source{
        50, 52,
        {mold_packet("SESSION002", 50,
                     {system_event('Q'), directory(7, "TEST")})}};
    FakeClock clock;
    core::CompleteFeedRebuildRunner runner;
    assert(runner.run(fixture.pipeline, owner, source, clock) ==
           core::CompleteFeedRebuildRunner::Result::Committed);
    assert(source.observed_session() == "SESSION002");
    assert(runner.stats().attempts == 1);
    assert(runner.stats().packets_forwarded == 1);
    assert(runner.stats().commits == 1);
    assert(runner.run(fixture.pipeline, owner, source, clock) ==
           core::CompleteFeedRebuildRunner::Result::NoReplacementPending);

    send(fixture.pipeline,
         mold_packet("SESSION003", 100, {system_event('O')}));
    VectorSource failed_source{100, 101, {}, true};
    assert(runner.run(fixture.pipeline, owner, failed_source, clock) ==
           core::CompleteFeedRebuildRunner::Result::SourceReadFailed);
    assert(owner.state() == core::ChannelRebuildOwner::State::Failed);
    assert(fixture.pipeline.replacement_pending());
    assert(runner.stats().source_read_failures == 1);
}

void test_complete_feed_build_isolated_then_adopted() {
    Fixture fixture;
    send(fixture.pipeline, mold_packet("SESSION001", 1, {system_event('Q')}));
    send(fixture.pipeline, mold_packet("SESSION002", 50, {system_event('O')}));
    assert(fixture.engine.validity() ==
           lob::domain::StateValidity::Quarantined);

    auto owner = make_owner(fixture);
    assert(owner.begin(fixture.pipeline, 50, 100) ==
           core::ChannelRebuildOwner::BeginResult::Started);
    const auto rebuilt = mold_packet(
        "SESSION002", 50,
        {system_event('Q'), directory(7, "TEST")});
    assert(owner.ingest_packet(rebuilt.data(), rebuilt.size(), 110) ==
           core::ChannelRebuildOwner::IngestResult::Accepted);
    assert(owner.rebuilt_engine() != nullptr);
    assert(owner.rebuilt_engine()->active_order_count() == 0);
    assert(owner.finish(52, 120) ==
           core::ChannelRebuildOwner::FinishResult::Verified);
    assert(owner.commit(fixture.pipeline) ==
           core::ChannelRebuildCoordinator::CommitResult::Committed);
    assert(owner.state() == core::ChannelRebuildOwner::State::Adopted);
    assert(owner.stats().messages_ingested == 2);

    send(fixture.pipeline, mold_packet(
        "SESSION002", 52, {add_order(7, "TEST", 1001)}));
    assert(fixture.pipeline.active_engine().active_order_count() == 1);
    assert(fixture.engine.active_order_count() == 0);
    BookEvent event{};
    assert(fixture.publication.try_consume(event));
    assert(event.type == BookEventType::ADD && event.order_id == 1001);

    // The same owner safely retires its previously adopted state only after a
    // second verified swap has redirected the active pipeline.
    send(fixture.pipeline, mold_packet(
        "SESSION003", 100, {system_event('O')}));
    assert(owner.begin(fixture.pipeline, 100, 200) ==
           core::ChannelRebuildOwner::BeginResult::Started);
    const auto second = mold_packet(
        "SESSION003", 100,
        {system_event('Q'), directory(9, "NEXT")});
    assert(owner.ingest_packet(second.data(), second.size(), 210) ==
           core::ChannelRebuildOwner::IngestResult::Accepted);
    assert(owner.finish(102, 220) ==
           core::ChannelRebuildOwner::FinishResult::Verified);
    assert(owner.commit(fixture.pipeline) ==
           core::ChannelRebuildCoordinator::CommitResult::Committed);
    send(fixture.pipeline, mold_packet(
        "SESSION003", 102, {add_order(9, "NEXT", 2001)}));
    assert(fixture.pipeline.active_engine().active_order_count() == 1);
    assert(fixture.pipeline.stock_directory().find(9) != nullptr);
    assert(owner.stats().rebuilds_adopted == 2);
}

void test_wrong_session_and_noncontiguous_source_fail_closed() {
    Fixture wrong_session;
    send(wrong_session.pipeline,
         mold_packet("SESSION001", 1, {system_event('Q')}));
    send(wrong_session.pipeline,
         mold_packet("SESSION002", 50, {system_event('O')}));
    auto first_owner = make_owner(wrong_session);
    assert(first_owner.begin(wrong_session.pipeline, 50, 0) ==
           core::ChannelRebuildOwner::BeginResult::Started);
    const auto wrong = mold_packet("SESSION009", 50, {system_event('Q')});
    assert(first_owner.ingest_packet(wrong.data(), wrong.size(), 1) ==
           core::ChannelRebuildOwner::IngestResult::WrongSession);
    assert(first_owner.state() == core::ChannelRebuildOwner::State::Failed);
    assert(&wrong_session.pipeline.active_engine() == &wrong_session.engine);

    Fixture discontinuity;
    send(discontinuity.pipeline,
         mold_packet("SESSION001", 1, {system_event('Q')}));
    send(discontinuity.pipeline,
         mold_packet("SESSION002", 50, {system_event('O')}));
    auto second_owner = make_owner(discontinuity);
    assert(second_owner.begin(discontinuity.pipeline, 50, 0) ==
           core::ChannelRebuildOwner::BeginResult::Started);
    const auto skipped = mold_packet("SESSION002", 51, {system_event('Q')});
    assert(second_owner.ingest_packet(skipped.data(), skipped.size(), 1) ==
           core::ChannelRebuildOwner::IngestResult::NonContiguous);
    assert(second_owner.commit(discontinuity.pipeline) ==
           core::ChannelRebuildCoordinator::CommitResult::InvalidState);
    assert(&discontinuity.pipeline.active_engine() == &discontinuity.engine);
}

}  // namespace

int main() {
    test_complete_feed_runner_owns_the_control_flow();
    test_complete_feed_build_isolated_then_adopted();
    test_wrong_session_and_noncontiguous_source_fail_closed();
    return 0;
}
