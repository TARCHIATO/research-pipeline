#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/IngestionPipeline.h"
#include "core/NormalizedEventCommitter.h"
#include "core/PublicationRing.h"
#include "sim/ScenarioDsl.h"
#include "sim/ScenarioPcap.h"

namespace {

using namespace lob::domain;

SourceIdentity source(FeedId feed = FeedId{1}) {
  const auto session = SessionId::from_text("COMMIT0001");
  assert(session);
  return {feed, ChannelId{1}, *session, TradingDay{20260822}};
}

SourceContext context(std::uint64_t sequence,
                      VenueInstrumentId locate = VenueInstrumentId{7}) {
  return {source(),
          FeedSequence{sequence},
          ExchangeTimestamp{sequence * 1000},
          std::nullopt,
          std::nullopt,
          locate,
          VenueTrackingNumber{3}};
}

NormalizedEvent directory_event() {
  return {context(1),
          InstrumentDirectoryEvent{InstrumentId{0}, VenueInstrumentId{7},
                                   *Symbol::from("TEST"), 4, Quantity{100}}};
}

NormalizedEvent market_open_event() {
  return {context(2, VenueInstrumentId{0}),
          SessionEvent{SessionEventCode::StartOfMarketHours}};
}

NormalizedEvent add_event(std::uint64_t order_id = 42) {
  return {context(3), AddOrderEvent{InstrumentId{0}, OrderId{order_id},
                                    Side::Buy, Quantity{100},
                                    *Price::from(1'250'000, 4), std::nullopt}};
}

NormalizedEvent extension_event(std::uint64_t sequence = 4) {
  AdapterExtensionEvent extension{};
  extension.type_code = 99;
  return {context(sequence), extension};
}

class RecordingCommitter final : public core::INormalizedEventCommitter {
public:
  core::PublicationChannel *publication = nullptr;
  std::size_t fail_on_attempt = std::numeric_limits<std::size_t>::max();
  std::size_t attempts = 0;
  bool publication_was_deferred = true;
  std::vector<NormalizedEvent> events;

  bool commit(const NormalizedEvent &event) noexcept override {
    ++attempts;
    if (publication != nullptr && publication->size_approx() != 0) {
      publication_was_deferred = false;
    }
    if (attempts == fail_on_attempt)
      return false;
    try {
      events.push_back(event);
      return true;
    } catch (...) {
      return false;
    }
  }
};

std::filesystem::path path_for(std::string_view suffix) {
#ifndef _WIN32
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ULL;
#endif
  static std::atomic_uint64_t counter{0};
  return std::filesystem::temp_directory_path() /
         ("lob_commit_" + std::string(suffix) + "_" + std::to_string(pid) +
          "_" + std::to_string(counter.fetch_add(1)));
}

void test_commit_precedes_publication_and_rejections_are_not_committed() {
  core::PublicationChannel publication;
  RecordingCommitter committer;
  committer.publication = &publication;
  LobEngine engine(32, 32, &publication);

  assert(engine.apply_with_commit(directory_event(), committer).status() ==
         TransitionStatus::Applied);
  assert(engine.apply_with_commit(market_open_event(), committer).status() ==
         TransitionStatus::Applied);
  assert(engine.apply_with_commit(add_event(), committer).status() ==
         TransitionStatus::Applied);
  assert(committer.events.size() == 3 && committer.publication_was_deferred);

  BookEvent published{};
  assert(publication.try_consume(published));
  assert(published.type == BookEventType::ADD && published.order_id == 42);
  assert(!publication.try_consume(published));

  const auto duplicate = engine.apply_with_commit(add_event(), committer);
  assert(duplicate.status() == TransitionStatus::Quarantined);
  assert(duplicate.error() == ErrorCode::DuplicateOrder);
  assert(committer.attempts == 3 && !publication.try_consume(published));
}

void test_commit_failure_quarantines_and_discards_publication() {
  core::PublicationChannel publication;
  RecordingCommitter committer;
  committer.publication = &publication;
  committer.fail_on_attempt = 1;
  LobEngine engine(32, 32, &publication);
  assert(engine.apply(directory_event()).status() == TransitionStatus::Applied);
  assert(engine.apply(market_open_event()).status() ==
         TransitionStatus::Applied);

  const auto result = engine.apply_with_commit(add_event(77), committer);
  assert(result.status() == TransitionStatus::Quarantined);
  assert(result.error() == ErrorCode::PersistenceFailure);
  assert(engine.validity() == StateValidity::Quarantined);
  assert(engine.get_order_shares(77) == 100);
  BookEvent published{};
  assert(!publication.try_consume(published));

  const auto blocked = engine.apply_with_commit(extension_event(), committer);
  assert(blocked.status() == TransitionStatus::Quarantined);
  assert(committer.attempts == 1);
}

void test_ignored_adapter_extension_is_committed_without_publication() {
  core::PublicationChannel publication;
  RecordingCommitter committer;
  committer.publication = &publication;
  LobEngine engine(16, 16, &publication);
  const auto result = engine.apply_with_commit(extension_event(), committer);
  assert(result.status() == TransitionStatus::Ignored);
  assert(committer.events.size() == 1);
  assert(committer.events.front().kind() == EventKind::AdapterExtension);
  BookEvent published{};
  assert(!publication.try_consume(published));
}

void test_journal_committer_enforces_exact_resume_sequence() {
  const auto path = path_for("sequence.journal");
  std::filesystem::remove(path);
  {
    core::JournalEventCommitter committer(path.string(), 101, {},
                                          core::journal::JournalSyncMode::None);
    assert(committer.ready());
    assert(committer.commit(directory_event()));
    assert(committer.commit(market_open_event()));
    assert(committer.committed_events() == 2);
    assert(committer.last_journal_sequence() == 102);
    assert(committer.next_journal_sequence() == 103);
  }
  auto scan = core::journal::JournalFileScanner::scan(path.string());
  assert(scan.status == core::journal::JournalScanStatus::Complete);
  assert(scan.event_count == 2 && scan.first_journal_sequence == 101 &&
         scan.last_journal_sequence == 102);
  {
    core::JournalEventCommitter resumed(path.string(), 103, {},
                                        core::journal::JournalSyncMode::None);
    assert(resumed.ready() && resumed.commit(add_event()));
    assert(resumed.last_journal_sequence() == 103);
    auto wrong_source = extension_event();
    wrong_source.context.source = source(FeedId{9});
    assert(!resumed.commit(wrong_source));
    assert(resumed.failed() && !resumed.ready());
  }
  {
    core::JournalEventCommitter mismatch(path.string(), 105, {},
                                         core::journal::JournalSyncMode::None);
    assert(!mismatch.ready() && !mismatch.commit(extension_event()));
    assert(mismatch.status() == core::JournalCommitterStatus::SequenceMismatch);
  }
  scan = core::journal::JournalFileScanner::scan(path.string());
  assert(scan.status == core::journal::JournalScanStatus::Complete);
  assert(scan.event_count == 3 && scan.last_journal_sequence == 103);
  std::filesystem::remove(path);
}

void test_journal_sequence_exhaustion_fails_closed() {
  const auto path = path_for("overflow.journal");
  std::filesystem::remove(path);
  core::JournalEventCommitter committer(
      path.string(), std::numeric_limits<std::uint64_t>::max(), {},
      core::journal::JournalSyncMode::None);
  assert(committer.ready() && committer.commit(extension_event()));
  assert(!committer.ready());
  assert(committer.status() == core::JournalCommitterStatus::SequenceExhausted);
  assert(!committer.next_journal_sequence());
  assert(!committer.commit(extension_event(5)));
  std::filesystem::remove(path);
}

void process_scenario(IngestionPipeline &pipeline,
                      std::string_view source_text) {
  const auto scenario = lob::sim::parse_scenario(source_text);
  assert(scenario);
  const auto capture = lob::sim::encode_scenario_pcap(
      scenario.scenario, lob::sim::default_pcap_config());
  assert(capture);
  const auto path = path_for("pipeline.pcap");
  assert(lob::sim::write_pcap_file(path.string(), capture.bytes) ==
         lob::sim::PcapEncodeError::None);
  (void)pipeline.process_file(path.string());
  assert(std::filesystem::remove(path));
}

IngestionPipeline::ProfilingConfig
pipeline_config(core::INormalizedEventCommitter &committer) {
  IngestionPipeline::ProfilingConfig config;
  config.adapter = IngestionPipeline::AdapterKind::NASDAQ_ITCH50;
  config.normalized_event_committer = &committer;
  config.print_final_report = false;
  config.report_stream = nullptr;
  return config;
}

constexpr std::string_view nominal_scenario = R"(
session COMMIT0001
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=Q
packet sequence=2
R locate=7 tracking=2 timestamp=2 stock=TEST market=Q financial=N round_lot=100 round_only=N issue_class=C issue_subtype="  " authenticity=P threshold=N ipo=N tier=1 etp=Y leverage=1 inverse=N
packet sequence=3
A locate=7 tracking=3 timestamp=3 order=42 side=B shares=100 stock=TEST price=1250000
end
)";

void test_pipeline_commits_accepted_events_and_reports_failure() {
  {
    net::NullGapRecoveryClient recovery;
    protocol::StockDirectory directory;
    core::PublicationChannel publication;
    RecordingCommitter committer;
    committer.publication = &publication;
    LobEngine engine(32, 32, &publication);
    IngestionPipeline pipeline(recovery, engine, directory,
                               pipeline_config(committer));
    process_scenario(pipeline, nominal_scenario);
    assert(pipeline.stats().itch_messages_decoded == 3);
    assert(pipeline.stats().normalized_events_committed == 3);
    assert(pipeline.stats().persistence_failures == 0);
    assert(committer.events.size() == 3 && committer.publication_was_deferred);
    BookEvent published{};
    assert(publication.try_consume(published));
    assert(published.type == BookEventType::ADD && published.order_id == 42);
  }
  {
    net::NullGapRecoveryClient recovery;
    protocol::StockDirectory directory;
    core::PublicationChannel publication;
    RecordingCommitter committer;
    committer.publication = &publication;
    committer.fail_on_attempt = 3;
    LobEngine engine(32, 32, &publication);
    IngestionPipeline pipeline(recovery, engine, directory,
                               pipeline_config(committer));
    process_scenario(pipeline, nominal_scenario);
    assert(pipeline.stats().normalized_events_committed == 2);
    assert(pipeline.stats().persistence_failures == 1);
    assert(pipeline.stats().transitions_rejected == 1);
    assert(engine.validity() == StateValidity::Quarantined);
    assert(engine.get_order_shares(42) == 100);
    BookEvent published{};
    assert(!publication.try_consume(published));
  }
}

void test_pipeline_export_matches_real_commit_boundary() {
  const auto path = path_for("pipeline-export.journal");
  std::filesystem::remove(path);
  core::JournalEventCommitter committer(
      path.string(), 101, {}, core::journal::JournalSyncMode::None);
  core::InterpretationExportGate export_gate(
      {true, 32, 2, true, false, true, true, true});
  net::NullGapRecoveryClient recovery;
  protocol::StockDirectory directory;
  LobEngine engine(32, 32);
  auto config = pipeline_config(committer);
  config.interpretation_export_gate = &export_gate;
  IngestionPipeline pipeline(recovery, engine, directory, config);
  process_scenario(pipeline, nominal_scenario);

  core::InterpretationEvent record{};
  std::uint64_t records = 0;
  while (export_gate.try_consume(record)) {
    assert(record.record_type == static_cast<std::uint8_t>(
        core::InterpretationRecordType::NormalizedEvent));
    assert(record.commit_succeeded == 1);
    assert(record.journal_sequence == 101 + records);
    ++records;
  }
  assert(records == 3);
  assert(export_gate.status().last_journal_sequence == 103);
  std::filesystem::remove(path);
}

void test_pipeline_export_without_committer_is_not_durable() {
  core::InterpretationExportGate export_gate(
      {true, 32, 2, true, false, true, true, true});
  net::NullGapRecoveryClient recovery;
  protocol::StockDirectory directory;
  LobEngine engine(32, 32);
  IngestionPipeline::ProfilingConfig config;
  config.adapter = IngestionPipeline::AdapterKind::NASDAQ_ITCH50;
  config.interpretation_export_gate = &export_gate;
  config.feed_id = FeedId{17};
  config.channel_id = ChannelId{19};
  config.trading_day = TradingDay{20260831};
  config.print_final_report = false;
  config.report_stream = nullptr;
  IngestionPipeline pipeline(recovery, engine, directory, config);
  process_scenario(pipeline, nominal_scenario);

  core::InterpretationEvent record{};
  std::uint64_t records = 0;
  while (export_gate.try_consume(record)) {
    assert(record.commit_succeeded == 0);
    assert(record.feed_id == FeedId{17} &&
           record.channel_id == ChannelId{19} &&
           record.trading_day == TradingDay{20260831});
    assert((record.flags & static_cast<std::uint32_t>(
        core::InterpretationEventFlag::HasJournalSequence)) == 0);
    ++records;
  }
  assert(records == 3);
}

} // namespace

int main() {
  test_commit_precedes_publication_and_rejections_are_not_committed();
  test_commit_failure_quarantines_and_discards_publication();
  test_ignored_adapter_extension_is_committed_without_publication();
  test_journal_committer_enforces_exact_resume_sequence();
  test_journal_sequence_exhaustion_fails_closed();
  test_pipeline_commits_accepted_events_and_reports_failure();
  test_pipeline_export_matches_real_commit_boundary();
  test_pipeline_export_without_committer_is_not_durable();
  std::cout << "Normalized-event commit boundary tests passed\n";
  return 0;
}
