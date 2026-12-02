#include <atomic>
#include <array>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "core/IngestionPipeline.h"
#include "net/RecoveryRetryScheduler.h"
#include "sim/ScenarioDsl.h"
#include "sim/ScenarioPcap.h"
#include "wire/BigEndianWriter.h"

#if defined(__GNUC__) || defined(__clang__)
#define LOB_TEST_NOINLINE __attribute__((noinline))
#else
#define LOB_TEST_NOINLINE
#endif

namespace {

IngestionPipeline::ProfilingConfig pipeline_config(
    IngestionPipeline::GapPolicy gap_policy =
        IngestionPipeline::GapPolicy::APPLY_AND_MARK_INVALID,
    std::string expected_session = "TESTSESS01",
    bool buffer_during_recovery = false) {
    IngestionPipeline::ProfilingConfig config;
    config.adapter = IngestionPipeline::AdapterKind::NASDAQ_ITCH50;
    config.gap_policy = gap_policy;
    config.expected_session = std::move(expected_session);
    config.expected_source_ipv4 = "10.0.0.1";
    config.expected_destination_ipv4 = "239.1.1.1";
    config.expected_source_port = 30'000;
    config.expected_destination_port = 30'001;
    config.validate_network_checksums = true;
    config.buffer_during_recovery = buffer_during_recovery;
    config.enforce_session_identity = !config.expected_session.empty();
    config.print_final_report = false;
    config.report_stream = nullptr;
    return config;
}

struct Fixture final {
    explicit Fixture(IngestionPipeline::GapPolicy policy =
                         IngestionPipeline::GapPolicy::APPLY_AND_MARK_INVALID,
                     std::string expected_session = "TESTSESS01")
        : engine(1'024, 1'024),
          pipeline(recovery, engine, directory,
                   pipeline_config(policy, std::move(expected_session))) {}

    net::NullGapRecoveryClient recovery;
    LobEngine engine;
    protocol::StockDirectory directory;
    IngestionPipeline pipeline;
};

template <typename FixtureType>
void process(FixtureType& fixture, std::string_view source) {
    const auto scenario = lob::sim::parse_scenario(source);
    assert(scenario);
    const auto capture = lob::sim::encode_scenario_pcap(
        scenario.scenario, lob::sim::default_pcap_config());
    assert(capture);
    static std::atomic_uint64_t counter{0};
    const auto nonce = std::chrono::steady_clock::now()
                           .time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
        ("lob_phase2_" + std::to_string(nonce) + "_" +
         std::to_string(counter.fetch_add(1)) + ".pcap");
    assert(lob::sim::write_pcap_file(path.string(), capture.bytes) ==
           lob::sim::PcapEncodeError::None);
    (void)fixture.pipeline.process_file(path.string());
    assert(std::filesystem::remove(path));
}

struct TransientRecovery final : net::IGapRecoveryClient {
    bool succeed = false;
    std::uint64_t calls = 0;

    bool request_replay(std::string_view, std::uint64_t first,
                        std::uint64_t count,
                        const net::ReplayMessageHandler& handler) override {
        ++calls;
        if (!succeed) return false;
        for (std::uint64_t index = 0; index < count; ++index) {
            std::array<std::uint8_t, 12> message{};
            message[0] = 'S';
            assert(lob::wire::write_unsigned(message, 3, 2, first + index));
            assert(lob::wire::write_unsigned(message, 5, 6, first + index));
            message[11] = 'Q';
            if (!handler(first + index, message.data(), message.size())) {
                return false;
            }
        }
        return true;
    }
};

struct BufferedFixture final {
    BufferedFixture()
        : engine(1'024, 1'024, &publication),
          retry_scheduler({1, 3, 10, 40, 100}),
          pipeline(recovery, engine, directory,
                   buffered_config(retry_scheduler, now_ns)) {}

    static IngestionPipeline::ProfilingConfig buffered_config(
        net::RecoveryRetryScheduler& scheduler, std::uint64_t& now) {
        auto config = pipeline_config(
            IngestionPipeline::GapPolicy::STOP_ON_GAP,
            "TESTSESS01", true);
        config.on_recovery_pending = [&](std::string_view session) {
            const auto result = scheduler.observe_pending(session, now);
            assert(result ==
                       net::RecoveryRetryScheduler::ObserveResult::Scheduled ||
                   result == net::RecoveryRetryScheduler::ObserveResult::AlreadyScheduled);
        };
        return config;
    }

    TransientRecovery recovery;
    core::PublicationChannel publication;
    LobEngine engine;
    protocol::StockDirectory directory;
    net::RecoveryRetryScheduler retry_scheduler;
    std::uint64_t now_ns = 0;
    IngestionPipeline pipeline;
};

LOB_TEST_NOINLINE void test_nominal_lifecycle_and_controls() {
    Fixture fixture;
    process(fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=Q
packet sequence=2
R locate=7 tracking=2 timestamp=2 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=1 inverse=N
packet sequence=3
A locate=7 tracking=3 timestamp=3 order=1001 side=B shares=100 stock=TEST price=123450
packet sequence=4
D locate=7 tracking=4 timestamp=4 order=1001
heartbeat sequence=5
end_session sequence=5
end
)");
    const auto& stats = fixture.pipeline.stats();
    assert(stats.packets_read == 6);
    assert(stats.itch_messages_decoded == 4);
    assert(stats.heartbeats == 1);
    assert(stats.end_of_sessions == 1);
    assert(stats.sequence.in_order == 4);
    assert(stats.sequence.controls_in_order == 2);
    assert(stats.sequence.gaps == 0 && stats.sequence.duplicates == 0);
    assert(stats.sessions_seen == 1);
    assert(fixture.directory.find(7) != nullptr);
    assert(fixture.engine.validity() == lob::domain::StateValidity::Valid);
}

LOB_TEST_NOINLINE void test_heartbeat_continuity_and_stale_control() {
    Fixture fixture;
    process(fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
heartbeat sequence=2
heartbeat sequence=1
packet sequence=2
S locate=0 tracking=2 timestamp=2 event=Q
end
)");
    const auto& stats = fixture.pipeline.stats();
    assert(stats.heartbeats == 2);
    assert(stats.itch_messages_decoded == 2);
    assert(stats.sequence.controls_in_order == 1);
    assert(stats.sequence.controls_stale == 1);
    assert(stats.sequence.control_gaps == 0);
    assert(stats.sequence.gaps == 0);
    assert(fixture.engine.validity() == lob::domain::StateValidity::Valid);
}

LOB_TEST_NOINLINE void test_heartbeat_gap_uses_scheduler_and_connects_live_buffer() {
    BufferedFixture fixture;
    process(fixture, R"(
session TESTSESS01
packet sequence=1
R locate=7 tracking=1 timestamp=1 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=1 inverse=N
heartbeat sequence=3
packet sequence=3
A locate=7 tracking=3 timestamp=3 order=9001 side=B shares=50 stock=TEST price=123400
end
)");
    assert(fixture.pipeline.stats().heartbeats == 1);
    assert(fixture.pipeline.stats().sequence.control_gaps == 1);
    assert(fixture.retry_scheduler.pending_sessions() == 1);
    assert(!fixture.pipeline.all_sessions_authoritative());
    assert(fixture.engine.get_order_shares(9001) == 0);

    fixture.recovery.succeed = true;
    fixture.now_ns = 10;
    const auto retry = fixture.retry_scheduler.tick(
        fixture.now_ns, [&](std::string_view session) {
            return fixture.pipeline.retry_session(session);
        });
    assert(retry.recovered == 1);
    assert(fixture.engine.get_order_shares(9001) == 50);
    assert(fixture.pipeline.all_sessions_authoritative());

    process(fixture, R"(
session TESTSESS01
end_session sequence=4
end
)");
    assert(fixture.pipeline.stats().end_of_sessions == 1);
    assert(fixture.pipeline.all_sessions_authoritative());
}

LOB_TEST_NOINLINE void test_synchronous_recovery_suppresses_historical_publication() {
    BufferedFixture fixture;
    fixture.recovery.succeed = true;
    process(fixture, R"(
session TESTSESS01
packet sequence=1
R locate=7 tracking=1 timestamp=1 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=1 inverse=N
packet sequence=3
A locate=7 tracking=3 timestamp=3 order=9100 side=B shares=75 stock=TEST price=123500
end
)");
    assert(fixture.pipeline.stats().sequence.recovered_gaps == 1);
    assert(fixture.engine.get_order_shares(9100) == 75);
    assert(fixture.engine.validity() == lob::domain::StateValidity::Valid);
    assert(!fixture.retry_scheduler.has_pending());
    BookEvent publication{};
    assert(!fixture.publication.try_consume(publication));
}

LOB_TEST_NOINLINE void test_sequence_fault_campaign() {
    Fixture fixture{IngestionPipeline::GapPolicy::STOP_ON_GAP};
    process(fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
packet sequence=1
S locate=0 tracking=2 timestamp=2 event=O
packet sequence=3
S locate=0 tracking=3 timestamp=3 event=O
packet sequence=2
S locate=0 tracking=4 timestamp=4 event=O
packet sequence=4
S locate=0 tracking=5 timestamp=5 event=O
end
)");
    const auto& stats = fixture.pipeline.stats();
    assert(stats.itch_messages_decoded == 1);
    assert(stats.sequence.gaps == 1);
    assert(stats.sequence.messages_lost == 1);
    assert(stats.sequence.duplicates == 1);
    assert(stats.sequence.recovery_failures == 1);
    assert(stats.messages_skipped_after_gap == 3);
    assert(stats.quarantine_events == 1);
    assert(fixture.recovery.calls() == 1);
    assert(fixture.engine.validity() ==
           lob::domain::StateValidity::Quarantined);
}

LOB_TEST_NOINLINE void test_best_effort_gap_marks_engine_non_authoritative() {
    Fixture fixture{IngestionPipeline::GapPolicy::APPLY_AND_MARK_INVALID};
    process(fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
packet sequence=3
S locate=0 tracking=2 timestamp=2 event=O
packet sequence=4
S locate=0 tracking=3 timestamp=3 event=O
end
)");
    const auto& stats = fixture.pipeline.stats();
    assert(stats.itch_messages_decoded == 3);
    assert(stats.sequence.gaps == 1);
    assert(stats.sequence.recovery_failures == 1);
    assert(stats.quarantine_events == 0);
    assert(fixture.engine.validity() ==
           lob::domain::StateValidity::Recovering);
}

LOB_TEST_NOINLINE void test_buffered_recovery_drain_and_publication_suppression() {
    BufferedFixture fixture;
    process(fixture, R"(
session TESTSESS01
packet sequence=1
R locate=7 tracking=1 timestamp=1 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=1 inverse=N
packet sequence=2
S locate=0 tracking=2 timestamp=2 event=Q
packet sequence=4
A locate=7 tracking=4 timestamp=4 order=1001 side=B shares=100 stock=TEST price=123450
packet sequence=5
A locate=7 tracking=5 timestamp=5 order=1002 side=B shares=200 stock=TEST price=123440
packet sequence=6
H locate=7 tracking=6 timestamp=6 stock=TEST state=P reason=LUDP
end
)");
    assert(fixture.engine.validity() ==
           lob::domain::StateValidity::Recovering);
    assert(fixture.engine.get_order_shares(1001) == 0);
    assert(fixture.engine.get_order_shares(1002) == 0);
    assert(fixture.pipeline.stats().messages_buffered_during_recovery == 3);
    assert(fixture.retry_scheduler.pending_sessions() == 1);
    assert(!fixture.pipeline.all_sessions_authoritative());
    BookEvent publication{};
    assert(!fixture.publication.try_consume(publication));

    fixture.recovery.succeed = true;
    fixture.now_ns = 10;
    const auto retry = fixture.retry_scheduler.tick(
        fixture.now_ns, [&](std::string_view session) {
            return fixture.pipeline.retry_session(session);
        });
    assert(retry.recovered == 1 && !fixture.retry_scheduler.has_pending());
    assert(fixture.pipeline.all_sessions_authoritative());
    assert(fixture.engine.validity() == lob::domain::StateValidity::Valid);
    assert(fixture.engine.get_order_shares(1001) == 100);
    assert(fixture.engine.get_order_shares(1002) == 200);
    assert(fixture.pipeline.stats().buffered_messages_drained == 3);
    const auto* auxiliary = fixture.engine.auxiliary_state(0);
    assert(auxiliary != nullptr && auxiliary->trading_status.has_value());
    assert(auxiliary->trading_status->context.capture_timestamp ==
           std::optional<lob::domain::CaptureTimestamp>{
               lob::domain::CaptureTimestamp{
                   1'700'000'000'004'000'000ULL}});
    assert(!fixture.publication.try_consume(publication));

    process(fixture, R"(
session TESTSESS01
packet sequence=7
A locate=7 tracking=7 timestamp=7 order=1003 side=B shares=300 stock=TEST price=123430
end
)");
    assert(fixture.publication.try_consume(publication));
    assert(publication.type == BookEventType::ADD);
    assert(publication.order_id == 1003);
    assert(!fixture.publication.try_consume(publication));
}

LOB_TEST_NOINLINE void test_independent_sessions_in_one_capture() {
    Fixture fixture{IngestionPipeline::GapPolicy::APPLY_AND_MARK_INVALID, ""};
    process(fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
session TESTSESS02
packet sequence=100
S locate=0 tracking=2 timestamp=2 event=O
session TESTSESS01
heartbeat sequence=2
session TESTSESS02
heartbeat sequence=101
session TESTSESS01
packet sequence=2
S locate=0 tracking=3 timestamp=3 event=Q
session TESTSESS02
packet sequence=101
S locate=0 tracking=4 timestamp=4 event=Q
end
)");
    const auto& stats = fixture.pipeline.stats();
    assert(stats.packets_read == 6);
    assert(stats.itch_messages_decoded == 4);
    assert(stats.sessions_seen == 2);
    assert(stats.sequence.in_order == 4);
    assert(stats.sequence.controls_in_order == 2);
    assert(stats.sequence.gaps == 0 && stats.sequence.duplicates == 0);
}

LOB_TEST_NOINLINE void test_active_session_replacement_is_quarantined_before_tracking() {
    auto fixture = std::make_unique<Fixture>();
    process(*fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
session TESTSESS02
packet sequence=1
S locate=0 tracking=2 timestamp=2 event=Q
session TESTSESS02
heartbeat sequence=2
end
)");
    const auto& stats = fixture->pipeline.stats();
    assert(stats.packets_read == 3);
    assert(stats.itch_messages_decoded == 1);
    assert(stats.sessions_seen == 1);
    assert(stats.session_replacements_detected == 1);
    assert(stats.session_replacement_packets_rejected == 2);
    assert(stats.session_replacements_after_clean_close == 0);
    assert(stats.quarantine_events == 1);
    assert(stats.sequence.gaps == 0);
    assert(fixture->recovery.calls() == 0);
    assert(fixture->engine.validity() ==
           lob::domain::StateValidity::Quarantined);
}

LOB_TEST_NOINLINE void test_replacement_after_clean_close_still_requires_rebuild() {
    auto fixture = std::make_unique<Fixture>();
    process(*fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
end_session sequence=2
session TESTSESS02
packet sequence=1
S locate=0 tracking=2 timestamp=2 event=Q
end
)");
    const auto& stats = fixture->pipeline.stats();
    assert(stats.end_of_sessions == 1);
    assert(stats.itch_messages_decoded == 1);
    assert(stats.sessions_seen == 1);
    assert(stats.session_replacements_detected == 1);
    assert(stats.session_replacement_packets_rejected == 1);
    assert(stats.session_replacements_after_clean_close == 1);
    assert(stats.quarantine_events == 1);
    assert(fixture->engine.validity() ==
           lob::domain::StateValidity::Quarantined);
}

LOB_TEST_NOINLINE void test_verified_rebuild_rebinds_complete_channel_state() {
    auto active = std::make_unique<Fixture>();
    process(*active, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=Q
session TESTSESS02
packet sequence=50
S locate=0 tracking=2 timestamp=2 event=O
end
)");
    assert(active->engine.validity() ==
           lob::domain::StateValidity::Quarantined);

    auto shadow = std::make_unique<Fixture>(
        IngestionPipeline::GapPolicy::APPLY_AND_MARK_INVALID,
        "TESTSESS02");
    process(*shadow, R"(
session TESTSESS02
packet sequence=50
S locate=0 tracking=1 timestamp=1 event=Q
packet sequence=51
R locate=7 tracking=2 timestamp=2 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=1 inverse=N
end
)");
    assert(shadow->engine.validity() == lob::domain::StateValidity::Valid);
    const auto digest = shadow->engine.state_digest();
    assert(digest);

    core::ChannelRebuildCoordinator coordinator;
    assert(active->pipeline.request_channel_rebuild(coordinator, 100) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(coordinator.begin(50, 101) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.record_batch(50, 2, 102) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.complete_source(52, 103) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.verify(52, true, true, *digest) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);

    protocol::StockDirectory incomplete_directory;
    assert(active->pipeline.commit_rebuilt_state(
               coordinator, shadow->engine, incomplete_directory) ==
           core::ChannelRebuildCoordinator::CommitResult::SwapRejected);
    assert(&active->pipeline.active_engine() == &active->engine);

    core::PublicationChannel publication;
    shadow->engine.set_publication_channel(&publication);
    assert(active->pipeline.commit_rebuilt_state(
               coordinator, shadow->engine, shadow->directory) ==
           core::ChannelRebuildCoordinator::CommitResult::Committed);
    assert(&active->pipeline.active_engine() == &shadow->engine);
    assert(&active->pipeline.stock_directory() == &shadow->directory);
    assert(active->pipeline.stats().rebuilt_states_adopted == 1);
    assert(active->pipeline.stats().rebuilt_states_rejected == 1);
    assert(active->pipeline.stats().sessions_seen == 2);

    process(*active, R"(
session TESTSESS02
packet sequence=52
A locate=7 tracking=3 timestamp=3 order=1001 side=B shares=100 stock=TEST price=123450
end
)");
    assert(shadow->engine.active_order_count() == 1);
    assert(active->engine.active_order_count() == 0);
    assert(active->engine.validity() ==
           lob::domain::StateValidity::Quarantined);
    assert(active->pipeline.stats().sequence.in_order == 2);

    BookEvent event{};
    assert(publication.try_consume(event));
    assert(event.type == BookEventType::ADD);
    assert(event.order_id == 1001);
    assert(!publication.try_consume(event));
}

LOB_TEST_NOINLINE void test_malformed_layers_and_unknown_type() {
    Fixture malformed;
    process(malformed, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
fault layer=mold truncate=1
packet sequence=2
S locate=0 tracking=2 timestamp=2 event=O
fault layer=ethernet truncate=1
end
)");
    assert(malformed.pipeline.stats().packets_read == 2);
    assert(malformed.pipeline.stats().mold_packets_malformed == 1);
    assert(malformed.pipeline.stats().network_frames_malformed == 1);
    assert(malformed.pipeline.stats().itch_messages_decoded == 0);

    Fixture unknown;
    process(unknown, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
fault layer=mold offset=22 value=90
end
)");
    assert(unknown.pipeline.stats().itch_messages_unsupported == 1);
    assert(unknown.pipeline.stats().itch_messages_decoded == 0);
    assert(unknown.pipeline.stats().itch_messages_malformed == 0);
    assert(unknown.pipeline.stats().quarantine_events == 1);
    assert(unknown.engine.validity() ==
           lob::domain::StateValidity::Quarantined);
}

LOB_TEST_NOINLINE void test_burst_and_sustained_expansion() {
    Fixture fixture;
    process(fixture, R"(
session TESTSESS01
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
repeat count=99 interval_ns=0
packet sequence=101
S locate=0 tracking=2 timestamp=2 event=Q
repeat count=99 interval_ns=1000
end
)");
    const auto& stats = fixture.pipeline.stats();
    assert(stats.packets_read == 200);
    assert(stats.itch_messages_decoded == 200);
    assert(stats.sequence.in_order == 200);
    assert(stats.sequence.gaps == 0 && stats.sequence.duplicates == 0);
    assert(fixture.engine.validity() == lob::domain::StateValidity::Valid);
}

}  // namespace

int main() {
    test_nominal_lifecycle_and_controls();
    test_heartbeat_continuity_and_stale_control();
    test_heartbeat_gap_uses_scheduler_and_connects_live_buffer();
    test_synchronous_recovery_suppresses_historical_publication();
    test_sequence_fault_campaign();
    test_best_effort_gap_marks_engine_non_authoritative();
    test_buffered_recovery_drain_and_publication_suppression();
    test_independent_sessions_in_one_capture();
    test_active_session_replacement_is_quarantined_before_tracking();
    test_replacement_after_clean_close_still_requires_rebuild();
    test_verified_rebuild_rebinds_complete_channel_state();
    test_malformed_layers_and_unknown_type();
    test_burst_and_sustained_expansion();
    return 0;
}
