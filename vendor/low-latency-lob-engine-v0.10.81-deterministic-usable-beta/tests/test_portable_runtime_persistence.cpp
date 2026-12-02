#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/PortableRuntimePersistence.h"

namespace {

using namespace lob::domain;

std::filesystem::path path_for(const char *suffix) {
#ifndef _WIN32
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ULL;
#endif
  return std::filesystem::temp_directory_path() /
         (std::string("lob_portable_runtime_") + suffix + "_" +
          std::to_string(pid));
}

SourceIdentity source() {
  const auto session = SessionId::from_text("RUNTIME001");
  assert(session);
  return {FeedId{1}, ChannelId{1}, *session, TradingDay{20260822}};
}

SourceContext context(std::uint64_t sequence,
                      VenueInstrumentId locate = VenueInstrumentId{7}) {
  return {source(),
          FeedSequence{sequence},
          ExchangeTimestamp{sequence * 1000},
          std::nullopt,
          std::nullopt,
          locate,
          VenueTrackingNumber{4}};
}

Price price(std::int64_t value) {
  const auto parsed = Price::from(value, 4);
  assert(parsed);
  return *parsed;
}

core::PortablePersistenceConfig
config_for(const std::filesystem::path &snapshot,
           const std::filesystem::path &journal) {
  core::PortablePersistenceConfig config;
  config.snapshot_path = snapshot.string();
  config.journal_path = journal.string();
  config.order_capacity = 32;
  config.state_limits.active_order_capacity = 32;
  config.state_limits.participant_position_capacity = 16;
  config.state_limits.match_capacity = 16;
  config.sync_mode = core::journal::JournalSyncMode::None;
  return config;
}

void remove_artifacts(const std::filesystem::path &snapshot,
                      const std::filesystem::path &journal) {
  std::filesystem::remove(snapshot);
  std::filesystem::remove(snapshot.string() + ".bak.1");
  std::filesystem::remove(snapshot.string() + ".bak.2");
  std::filesystem::remove(snapshot.string() + ".manifest");
  std::filesystem::remove(snapshot.string() + ".manifest.bak.1");
  std::filesystem::remove(snapshot.string() + ".manifest.bak.2");
  std::filesystem::remove(journal);
}

void establish_book(core::PortableRuntimeState &state) {
  const char ticker[8] = {'T', 'E', 'S', 'T', ' ', ' ', ' ', ' '};
  const auto *registered =
      state.directory().register_instrument(7, ticker, 100, 0);
  assert(registered && registered->internal_instrument_id == 0);
  const NormalizedEvent directory{
      context(1),
      InstrumentDirectoryEvent{InstrumentId{0}, VenueInstrumentId{7},
                               *Symbol::from("TEST"), 4, Quantity{100}}};
  const NormalizedEvent market_open{
      context(2, VenueInstrumentId{0}),
      SessionEvent{SessionEventCode::StartOfMarketHours}};
  const NormalizedEvent add{
      context(3), AddOrderEvent{InstrumentId{0}, OrderId{42}, Side::Buy,
                                Quantity{100}, price(12'500), std::nullopt}};
  assert(
      state.engine().apply_with_commit(directory, state.committer()).status() ==
      TransitionStatus::Applied);
  assert(state.engine()
             .apply_with_commit(market_open, state.committer())
             .status() == TransitionStatus::Applied);
  assert(state.engine().apply_with_commit(add, state.committer()).status() ==
         TransitionStatus::Applied);
}

void test_fresh_checkpoint_snapshot_restart_and_backup_fallback() {
  const auto snapshot = path_for("lifecycle.snapshot");
  const auto journal = path_for("lifecycle.journal");
  remove_artifacts(snapshot, journal);
  auto config = config_for(snapshot, journal);

  auto started = core::PortableRuntimePersistence::start(config);
  assert(started && started.status == core::PortableStartupStatus::ReadyFresh);
  assert(std::filesystem::exists(journal));
  establish_book(*started.state);
  assert(started.state->current_journal_sequence() == 2);
  assert(started.state->checkpoint(2));
  started.state.reset();

  started = core::PortableRuntimePersistence::start(config);
  assert(started &&
         started.status ==
             core::PortableStartupStatus::ReadyFromSnapshotAndJournal);
  assert(started.state->engine().get_order_shares(42) == 100);
  const NormalizedEvent cancel{context(4),
                               CancelOrderEvent{OrderId{42}, Quantity{10}}};
  assert(started.state->engine()
             .apply_with_commit(cancel, started.state->committer())
             .status() == TransitionStatus::Applied);
  assert(started.state->checkpoint(2));
  assert(std::filesystem::exists(snapshot.string() + ".bak.1"));
  started.state.reset();

  {
    std::fstream corrupt(snapshot,
                         std::ios::binary | std::ios::in | std::ios::out);
    assert(corrupt);
    char byte = 0;
    corrupt.read(&byte, 1);
    byte ^= 1;
    corrupt.seekp(0);
    corrupt.write(&byte, 1);
  }
  started = core::PortableRuntimePersistence::start(config);
  assert(started && started.state->restored_from_backup());
  assert(started.state->engine().get_order_shares(42) == 90);
  started.state.reset();

  std::filesystem::remove(snapshot);
  std::filesystem::remove(snapshot.string() + ".bak.1");
  std::filesystem::remove(snapshot.string() + ".manifest");
  std::filesystem::remove(snapshot.string() + ".manifest.bak.1");
  started = core::PortableRuntimePersistence::start(config);
  assert(started &&
         started.status == core::PortableStartupStatus::ReadyFromJournal);
  assert(started.state->engine().get_order_shares(42) == 90);
  started.state.reset();
  remove_artifacts(snapshot, journal);
}

void test_ambiguous_and_incomplete_artifacts_fail_closed() {
  const auto snapshot = path_for("policy.snapshot");
  const auto journal = path_for("policy.journal");
  remove_artifacts(snapshot, journal);
  auto config = config_for(snapshot, journal);
  auto started = core::PortableRuntimePersistence::start(config);
  assert(started);
  establish_book(*started.state);
  assert(started.state->checkpoint(2));
  started.state.reset();

  config.resume_state = false;
  started = core::PortableRuntimePersistence::start(config);
  assert(!started && started.status ==
                         core::PortableStartupStatus::ExistingArtifactsRefused);

  config.resume_state = true;
  std::filesystem::remove(journal);
  started = core::PortableRuntimePersistence::start(config);
  assert(!started &&
         started.status == core::PortableStartupStatus::IncompleteArtifactSet);
  remove_artifacts(snapshot, journal);
}

void test_journal_only_requires_global_sequence_zero() {
  const auto snapshot = path_for("gap.snapshot");
  const auto journal = path_for("gap.journal");
  remove_artifacts(snapshot, journal);
  AdapterExtensionEvent extension{};
  extension.type_code = 7;
  const NormalizedEvent event{context(1), extension};
  {
    core::journal::JournalFileWriter writer(
        journal.string(), {}, core::journal::JournalSyncMode::None);
    assert(writer.is_open() &&
           writer.append(std::span<const NormalizedEvent>{&event, 1}, 5));
  }
  const auto started =
      core::PortableRuntimePersistence::start(config_for(snapshot, journal));
  assert(!started &&
         started.status == core::PortableStartupStatus::RestartFailed);
  assert(started.restart_status == core::RestartStatus::CutoverMismatch);
  remove_artifacts(snapshot, journal);
}

void test_incomplete_tail_is_repaired_before_restart() {
  const auto snapshot = path_for("tail.snapshot");
  const auto journal = path_for("tail.journal");
  remove_artifacts(snapshot, journal);
  auto config = config_for(snapshot, journal);
  auto started = core::PortableRuntimePersistence::start(config);
  assert(started);
  establish_book(*started.state);
  const NormalizedEvent cancel{context(4),
                               CancelOrderEvent{OrderId{42}, Quantity{10}}};
  assert(started.state->engine()
             .apply_with_commit(cancel, started.state->committer())
             .status() == TransitionStatus::Applied);
  started.state.reset();

  const auto committed_size = std::filesystem::file_size(journal);
  assert(committed_size != 0);
  std::filesystem::resize_file(journal, committed_size - 1);
  started = core::PortableRuntimePersistence::start(config);
  assert(started &&
         started.status == core::PortableStartupStatus::ReadyFromJournal);
  assert(started.state->recovered_incomplete_tail());
  assert(started.state->current_journal_sequence() == 2);
  assert(started.state->engine().get_order_shares(42) == 100);
  started.state.reset();

  const auto scan = core::journal::JournalFileScanner::scan(journal.string());
  assert(scan.status == core::journal::JournalScanStatus::Complete);
  assert(scan.event_count == 3 && scan.last_journal_sequence == 2);
  remove_artifacts(snapshot, journal);
}

void test_manifest_authorizes_journal_extension() {
  const auto snapshot = path_for("extension.snapshot");
  const auto journal = path_for("extension.journal");
  remove_artifacts(snapshot, journal);
  const auto config = config_for(snapshot, journal);
  auto started = core::PortableRuntimePersistence::start(config);
  assert(started);
  establish_book(*started.state);
  assert(started.state->checkpoint(2));
  const NormalizedEvent cancel{context(4),
                               CancelOrderEvent{OrderId{42}, Quantity{10}}};
  assert(started.state->engine()
             .apply_with_commit(cancel, started.state->committer())
             .status() == TransitionStatus::Applied);
  started.state.reset();

  started = core::PortableRuntimePersistence::start(config);
  assert(started && started.status ==
                        core::PortableStartupStatus::ReadyFromSnapshotAndJournal);
  assert(started.state->current_journal_sequence() == 3);
  assert(started.state->engine().get_order_shares(42) == 90);
  started.state.reset();
  remove_artifacts(snapshot, journal);
}

void test_valid_but_mismatched_manifest_is_refused() {
  const auto snapshot = path_for("mismatch.snapshot");
  const auto journal = path_for("mismatch.journal");
  remove_artifacts(snapshot, journal);
  const auto config = config_for(snapshot, journal);
  auto started = core::PortableRuntimePersistence::start(config);
  assert(started);
  establish_book(*started.state);
  assert(started.state->checkpoint(2));
  started.state.reset();

  const auto manifest_path = snapshot.string() + ".manifest";
  auto manifest = core::PersistenceManifestFile::restore(manifest_path);
  assert(manifest);
  manifest->journal_prefix_digest[0] ^= 1;
  assert(core::PersistenceManifestFile::write(manifest_path, *manifest, 2));
  std::filesystem::remove(manifest_path + ".bak.1");
  started = core::PortableRuntimePersistence::start(config);
  assert(!started &&
         started.status == core::PortableStartupStatus::RestartFailed);
  assert(started.restart_status == core::RestartStatus::ManifestMismatch);
  remove_artifacts(snapshot, journal);
}

void test_segmented_manifest_cannot_enter_single_journal_restart() {
  const auto snapshot = path_for("segmented-manifest.snapshot");
  const auto journal = path_for("segmented-manifest.journal");
  remove_artifacts(snapshot, journal);
  const auto config = config_for(snapshot, journal);
  auto started = core::PortableRuntimePersistence::start(config);
  assert(started);
  establish_book(*started.state);
  assert(started.state->checkpoint(2));
  started.state.reset();

  const auto manifest_path = snapshot.string() + ".manifest";
  auto manifest = core::PersistenceManifestFile::restore(manifest_path);
  assert(manifest && !manifest->segment_catalog);
  core::SegmentCatalogBinding binding;
  binding.generation = 5;
  binding.checkpoint_segment_id = 2;
  binding.artifact_digest.fill(0xA5);
  manifest->segment_catalog = binding;
  assert(core::PersistenceManifestFile::write(manifest_path, *manifest, 2));
  std::filesystem::remove(manifest_path + ".bak.1");

  started = core::PortableRuntimePersistence::start(config);
  assert(!started &&
         started.status == core::PortableStartupStatus::RestartFailed);
  assert(started.restart_status == core::RestartStatus::ManifestMismatch);
  remove_artifacts(snapshot, journal);
}

void test_pre_manifest_snapshot_requires_complete_journal_history() {
  const auto snapshot = path_for("migration.snapshot");
  const auto journal = path_for("migration.journal");
  remove_artifacts(snapshot, journal);
  const auto config = config_for(snapshot, journal);
  auto started = core::PortableRuntimePersistence::start(config);
  assert(started);
  establish_book(*started.state);
  assert(started.state->checkpoint(2));
  started.state.reset();
  std::filesystem::remove(snapshot.string() + ".manifest");
  std::filesystem::remove(snapshot.string() + ".manifest.bak.1");

  started = core::PortableRuntimePersistence::start(config);
  assert(started &&
         started.status == core::PortableStartupStatus::ReadyFromJournal);
  assert(started.state->engine().get_order_shares(42) == 100);
  started.state.reset();

  std::filesystem::resize_file(journal, 0);
  started = core::PortableRuntimePersistence::start(config);
  assert(!started &&
         started.status == core::PortableStartupStatus::RestartFailed);
  assert(started.restart_status == core::RestartStatus::CutoverMismatch);
  remove_artifacts(snapshot, journal);
}

} // namespace

int main() {
  test_fresh_checkpoint_snapshot_restart_and_backup_fallback();
  test_ambiguous_and_incomplete_artifacts_fail_closed();
  test_journal_only_requires_global_sequence_zero();
  test_incomplete_tail_is_repaired_before_restart();
  test_manifest_authorizes_journal_extension();
  test_valid_but_mismatched_manifest_is_refused();
  test_segmented_manifest_cannot_enter_single_journal_restart();
  test_pre_manifest_snapshot_requires_complete_journal_history();
  std::cout << "Portable runtime persistence tests passed\n";
  return 0;
}
