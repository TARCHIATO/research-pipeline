#include <cassert>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/JournalBatchCodec.h"
#include "core/JournalFile.h"
#include "core/TransactionalRestart.h"

namespace {

using namespace lob::domain;
using core::CompleteSnapshotFile;
using core::CompleteSnapshotLimits;
using core::RestartStatus;
using core::TransactionalRestart;
using core::journal::JournalBatchCodec;
using core::journal::JournalFileWriter;
using core::journal::JournalSyncMode;

std::filesystem::path path_for(const char *suffix) {
#ifndef _WIN32
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ULL;
#endif
  return std::filesystem::temp_directory_path() /
         (std::string("lob_restart_") + suffix + "_" + std::to_string(pid));
}

SourceIdentity source(FeedId feed = FeedId{1}) {
  const auto session = SessionId::from_text("RESTART001");
  assert(session);
  return {feed, ChannelId{2}, *session, TradingDay{20260822}};
}

SourceContext context(std::uint64_t sequence, VenueInstrumentId locate,
                      FeedId feed = FeedId{1}) {
  return {source(feed),
          FeedSequence{sequence},
          ExchangeTimestamp{sequence * 1000},
          std::nullopt,
          std::nullopt,
          locate,
          VenueTrackingNumber{9}};
}

Price price(std::int64_t value) {
  const auto parsed = Price::from(value, 4);
  assert(parsed);
  return *parsed;
}

InstrumentDirectoryEvent
directory_event(InstrumentId id = InstrumentId{0},
                VenueInstrumentId locate = VenueInstrumentId{77},
                std::string_view symbol = "BASE") {
  return {id, locate, *Symbol::from(symbol), 4, Quantity{100}};
}

core::StateDigest write_snapshot(const std::filesystem::path &path,
                                 std::uint64_t journal_sequence = 100) {
  std::filesystem::remove(path);
  LobEngine engine(16, 16, nullptr, 16, 16);
  protocol::StockDirectory directory;
  const char ticker[8] = {'B', 'A', 'S', 'E', ' ', ' ', ' ', ' '};
  const auto *registered = directory.register_instrument(77, ticker, 100, 0);
  assert(registered && registered->internal_instrument_id == 0);
  assert(engine.apply({context(1, VenueInstrumentId{77}), directory_event()})
             .status() == TransitionStatus::Applied);
  assert(engine
             .apply({context(2, VenueInstrumentId{77}),
                     SessionEvent{SessionEventCode::StartOfMarketHours}})
             .status() == TransitionStatus::Applied);
  assert(engine
             .apply({context(3, VenueInstrumentId{77}),
                     AddOrderEvent{InstrumentId{0}, OrderId{100}, Side::Buy,
                                   Quantity{50}, price(10'000), std::nullopt}})
             .status() == TransitionStatus::Applied);
  const auto digest = engine.state_digest();
  assert(digest);
  assert(CompleteSnapshotFile::write(path.string(), engine, directory,
                                     journal_sequence, 1));
  return *digest;
}

void write_journal(const std::filesystem::path &path,
                   const std::vector<NormalizedEvent> &values,
                   std::uint64_t first_sequence) {
  std::filesystem::remove(path);
  JournalFileWriter writer(path.string(), {}, JournalSyncMode::None);
  assert(writer.is_open() && writer.append(values, first_sequence));
}

void write_bytes(const std::filesystem::path &path,
                 std::span<const std::uint8_t> bytes) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  assert(output);
  output.write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
  output.flush();
  assert(output);
}

CompleteSnapshotLimits limits() {
  CompleteSnapshotLimits value;
  value.active_order_capacity = 16;
  value.participant_position_capacity = 16;
  value.match_capacity = 16;
  return value;
}

std::vector<NormalizedEvent> successful_tail() {
  return {
      {context(4, VenueInstrumentId{77}),
       CancelOrderEvent{OrderId{100}, Quantity{10}}},
      {context(5, VenueInstrumentId{88}),
       directory_event(InstrumentId{1}, VenueInstrumentId{88}, "NEXT")},
      {context(6, VenueInstrumentId{88}),
       AddOrderEvent{InstrumentId{1}, OrderId{200}, Side::Sell, Quantity{25},
                     price(20'000), std::nullopt}},
  };
}

NormalizedEvent diagnostic(std::uint64_t feed_sequence) {
  AdapterExtensionEvent value{};
  value.type_code = 42;
  return {context(feed_sequence, VenueInstrumentId{77}), value};
}

void test_snapshot_and_post_cutover_journal_restore_transactionally() {
  const auto snapshot_path = path_for("success.snapshot");
  const auto journal_path = path_for("success.journal");
  write_snapshot(snapshot_path);
  write_journal(journal_path, successful_tail(), 101);

  auto restored = TransactionalRestart::restore(
      snapshot_path.string(), journal_path.string(), limits());
  assert(restored && restored.state->snapshot_journal_sequence == 100);
  assert(restored.state->last_journal_sequence == 103);
  assert(restored.state->journal_events_applied == 3 &&
         restored.state->journal_events_skipped == 0);
  assert(restored.state->engine->get_order_shares(100) == 40);
  assert(restored.state->engine->get_order_shares(200) == 25);
  const auto *next = restored.state->directory->find(88);
  assert(next && next->internal_instrument_id == 1);
  assert(restored.state->engine->check_consistency().valid());
  assert(restored.state->engine->state_digest() ==
         restored.state->state_digest);

  std::filesystem::remove(snapshot_path);
  std::filesystem::remove(journal_path);
}

void test_cutover_inside_batch_skips_history_without_reapplying_it() {
  const auto snapshot_path = path_for("skip.snapshot");
  const auto journal_path = path_for("skip.journal");
  const auto snapshot_digest = write_snapshot(snapshot_path);
  const std::vector<NormalizedEvent> values{diagnostic(2), diagnostic(3),
                                            diagnostic(4)};
  write_journal(journal_path, values, 99);

  const auto restored = TransactionalRestart::restore(
      snapshot_path.string(), journal_path.string(), limits());
  assert(restored && restored.state->journal_events_skipped == 2);
  assert(restored.state->journal_events_applied == 0);
  assert(restored.state->journal_events_ignored == 1);
  assert(restored.state->last_journal_sequence == 101);
  assert(restored.state->state_digest == snapshot_digest);

  std::filesystem::remove(snapshot_path);
  std::filesystem::remove(journal_path);
}

void test_cutover_source_and_apply_failures_expose_no_state() {
  const auto snapshot_path = path_for("reject.snapshot");
  const auto journal_path = path_for("reject.journal");
  write_snapshot(snapshot_path);

  write_journal(journal_path, {diagnostic(4)}, 102);
  auto result = TransactionalRestart::restore(snapshot_path.string(),
                                              journal_path.string(), limits());
  assert(!result && result.status == RestartStatus::CutoverMismatch &&
         !result.state);

  write_journal(journal_path, {diagnostic(4)}, 99);
  result = TransactionalRestart::restore(snapshot_path.string(),
                                         journal_path.string(), limits());
  assert(!result && result.status == RestartStatus::CutoverMismatch);

  write_journal(journal_path,
                {{context(4, VenueInstrumentId{77}, FeedId{9}),
                  CancelOrderEvent{OrderId{100}, Quantity{1}}}},
                101);
  result = TransactionalRestart::restore(snapshot_path.string(),
                                         journal_path.string(), limits());
  assert(!result && result.status == RestartStatus::SourceMismatch);

  write_journal(journal_path,
                {{context(4, VenueInstrumentId{77}),
                  CancelOrderEvent{OrderId{999}, Quantity{1}}}},
                101);
  result = TransactionalRestart::restore(snapshot_path.string(),
                                         journal_path.string(), limits());
  assert(!result && result.status == RestartStatus::ApplyRejected);
  assert(result.failed_journal_sequence == 101 &&
         result.transition_error == ErrorCode::UnknownOrder && !result.state);

  std::filesystem::remove(snapshot_path);
  std::filesystem::remove(journal_path);
}

void test_directory_and_journal_artifact_failures_are_fatal() {
  const auto snapshot_path = path_for("artifact.snapshot");
  const auto journal_path = path_for("artifact.journal");
  write_snapshot(snapshot_path);

  const std::vector<NormalizedEvent> bad_directory{
      {context(4, VenueInstrumentId{88}),
       directory_event(InstrumentId{5}, VenueInstrumentId{88}, "BAD")}};
  write_journal(journal_path, bad_directory, 101);
  auto result = TransactionalRestart::restore(snapshot_path.string(),
                                              journal_path.string(), limits());
  assert(!result && result.status == RestartStatus::DirectoryMismatch);

  const auto encoded = JournalBatchCodec::encode(successful_tail(), 101);
  assert(encoded && encoded->size() > 1);
  write_bytes(journal_path, std::span<const std::uint8_t>{*encoded}.first(
                                encoded->size() - 1));
  result = TransactionalRestart::restore(snapshot_path.string(),
                                         journal_path.string(), limits());
  assert(!result && result.status == RestartStatus::JournalInvalid);

  auto snapshot_bytes = std::vector<std::uint8_t>(
      std::istreambuf_iterator<char>(
          std::ifstream(snapshot_path, std::ios::binary).rdbuf()),
      std::istreambuf_iterator<char>());
  assert(!snapshot_bytes.empty());
  snapshot_bytes.back() ^= 1;
  write_bytes(snapshot_path, snapshot_bytes);
  write_journal(journal_path, successful_tail(), 101);
  result = TransactionalRestart::restore(snapshot_path.string(),
                                         journal_path.string(), limits());
  assert(!result && result.status == RestartStatus::SnapshotInvalid);

  std::filesystem::remove(snapshot_path);
  std::filesystem::remove(journal_path);
}

void test_restart_refuses_an_active_journal_writer() {
  const auto snapshot_path = path_for("lease.snapshot");
  const auto journal_path = path_for("lease.journal");
  write_snapshot(snapshot_path);
  std::filesystem::remove(journal_path);
  {
    JournalFileWriter writer(journal_path.string(), {}, JournalSyncMode::None);
    assert(writer.is_open() && writer.append(successful_tail(), 101));
    const auto result = TransactionalRestart::restore(
        snapshot_path.string(), journal_path.string(), limits());
    assert(!result && result.status == RestartStatus::JournalInvalid);
  }
  const auto restored = TransactionalRestart::restore(
      snapshot_path.string(), journal_path.string(), limits());
  assert(restored && restored.state->journal_events_applied == 3);
  std::filesystem::remove(snapshot_path);
  std::filesystem::remove(journal_path);
}

void test_journal_only_restart_requires_complete_history_from_zero() {
  const auto journal_path = path_for("journal_only.journal");
  const std::vector<NormalizedEvent> history{
      {context(1, VenueInstrumentId{77}), directory_event()},
      {context(2, VenueInstrumentId{0}),
       SessionEvent{SessionEventCode::StartOfMarketHours}},
      {context(3, VenueInstrumentId{77}),
       AddOrderEvent{InstrumentId{0}, OrderId{500}, Side::Buy, Quantity{60},
                     price(15'000), std::nullopt}}};
  write_journal(journal_path, history, 0);

  auto restored =
      TransactionalRestart::restore_journal(journal_path.string(), limits());
  assert(restored && restored.journal_scan.first_journal_sequence == 0);
  assert(restored.state->journal_events_applied == 3);
  assert(restored.state->last_journal_sequence == 2);
  assert(restored.state->engine->get_order_shares(500) == 60);
  const auto *instrument = restored.state->directory->find(77);
  assert(instrument && instrument->internal_instrument_id == 0);

  restored =
      TransactionalRestart::restore_journal(journal_path.string(), limits(), 1);
  assert(!restored && restored.status == RestartStatus::CutoverMismatch);

  std::filesystem::remove(journal_path);
  {
    JournalFileWriter writer(journal_path.string(), {}, JournalSyncMode::None);
    assert(writer.is_open());
  }
  restored =
      TransactionalRestart::restore_journal(journal_path.string(), limits());
  assert(restored && !restored.journal_scan.first_journal_sequence);
  assert(restored.state->engine->validity() == StateValidity::Initializing);
  assert(restored.state->journal_events_applied == 0);
  std::filesystem::remove(journal_path);
}

} // namespace

int main() {
  test_snapshot_and_post_cutover_journal_restore_transactionally();
  test_cutover_inside_batch_skips_history_without_reapplying_it();
  test_cutover_source_and_apply_failures_expose_no_state();
  test_directory_and_journal_artifact_failures_are_fatal();
  test_restart_refuses_an_active_journal_writer();
  test_journal_only_restart_requires_complete_history_from_zero();
  std::cout << "Transactional snapshot and journal restart tests passed\n";
  return 0;
}
