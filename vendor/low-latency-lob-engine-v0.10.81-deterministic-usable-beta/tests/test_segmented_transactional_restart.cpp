#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/JournalSegmentCatalog.h"
#include "core/SegmentedArtifactCleanup.h"
#include "core/SegmentedCatalogCompaction.h"
#include "core/SegmentedEventCommitter.h"
#include "core/SegmentedRestartAuthority.h"
#include "core/SegmentedRuntimeHandoff.h"
#include "core/TransactionalRestart.h"

namespace {

using namespace lob::domain;
using core::CompleteSnapshotFile;
using core::CompleteSnapshotLimits;
using core::PersistenceManifest;
using core::RestartStatus;
using core::SegmentCatalogBinding;
using core::SegmentedArtifactCleanup;
using core::SegmentedCatalogCompactionStatus;
using core::SegmentedCatalogCompactor;
using core::SegmentedCleanupArtifactKind;
using core::SegmentedCleanupDisposition;
using core::SegmentedCleanupStatus;
using core::SegmentedJournalEventCommitter;
using core::SegmentedRestartAuthority;
using core::SegmentedRestartAuthorityStatus;
using core::SegmentedRetentionArtifactKind;
using core::SegmentedRetentionPruneStatus;
using core::SegmentedRotationPreparationStatus;
using core::SegmentedRotationPublicationStatus;
using core::SegmentedRuntimeHandoff;
using core::SegmentedRuntimeHandoffStatus;
using core::TransactionalRestart;
using core::journal::JournalFileScanner;
using core::journal::JournalFileWriter;
using core::journal::JournalScanStatus;
using core::journal::JournalSegmentCatalog;
using core::journal::JournalSegmentCatalogCodec;
using core::journal::JournalSegmentCatalogIdentity;
using core::journal::JournalSegmentDescriptor;
using core::journal::JournalSegmentLayout;
using core::journal::JournalSegmentState;
using core::journal::JournalSyncMode;
using core::journal::SegmentedJournalStatus;
using lob::utils::Sha256;

SourceIdentity source() {
  const auto session = SessionId::from_text("SEGREST001");
  assert(session);
  return {FeedId{1}, ChannelId{2}, *session, TradingDay{20260823}};
}

SourceContext context(std::uint64_t sequence, VenueInstrumentId locate) {
  return {source(),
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

Sha256::Digest digest(std::uint8_t seed) {
  Sha256::Digest value{};
  for (std::size_t index = 0; index < value.size(); ++index)
    value[index] = static_cast<std::uint8_t>(seed + index);
  return value;
}

CompleteSnapshotLimits limits() {
  CompleteSnapshotLimits value;
  value.active_order_capacity = 16;
  value.participant_position_capacity = 16;
  value.match_capacity = 16;
  return value;
}

std::string unique_base(const char *suffix) {
#ifndef _WIN32
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ULL;
#endif
  const auto nonce =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return (std::filesystem::temp_directory_path() /
          (std::string("lob_segmented_restart_") + suffix + "_" +
           std::to_string(pid) + "_" + std::to_string(nonce)))
      .string();
}

std::string segment_path(const std::string &base, std::uint64_t id) {
  const auto path = JournalSegmentLayout::path(base, id);
  assert(path);
  return *path;
}

void write_snapshot(const std::string &path) {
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
  assert(CompleteSnapshotFile::write(path, engine, directory, 100, 1));
}

std::vector<NormalizedEvent> history() {
  AdapterExtensionEvent first{};
  first.type_code = 41;
  AdapterExtensionEvent second{};
  second.type_code = 42;
  return {{context(10, VenueInstrumentId{77}), first},
          {context(11, VenueInstrumentId{77}), second}};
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

void write_segment(const std::string &path,
                   const std::vector<NormalizedEvent> &events,
                   std::uint64_t first_sequence, bool replace = true) {
  if (replace)
    std::filesystem::remove(path);
  JournalFileWriter writer(path, {}, JournalSyncMode::None);
  assert(writer.is_open());
  if (!events.empty())
    assert(writer.append(events, first_sequence));
}

JournalSegmentDescriptor descriptor(const std::string &path, std::uint64_t id,
                                    JournalSegmentState state,
                                    const Sha256::Digest &previous) {
  const auto scan = JournalFileScanner::scan(path);
  assert(scan.status == JournalScanStatus::Complete);
  return {id,
          state,
          scan.committed_bytes,
          scan.event_count,
          scan.first_journal_sequence,
          scan.last_journal_sequence,
          scan.source,
          scan.committed_digest,
          previous};
}

struct Fixture final {
  std::string base;
  std::string snapshot_path;
  std::string sealed_path;
  std::string active_path;
  JournalSegmentCatalogIdentity identity;
  PersistenceManifest manifest;
};

Fixture make_fixture(const char *suffix,
                     const std::vector<NormalizedEvent> &tail) {
  Fixture fixture;
  fixture.base = unique_base(suffix);
  fixture.snapshot_path = fixture.base + ".snapshot";
  fixture.sealed_path = segment_path(fixture.base, 7);
  fixture.active_path = segment_path(fixture.base, 8);
  write_snapshot(fixture.snapshot_path);
  write_segment(fixture.sealed_path, history(), 99);
  write_segment(fixture.active_path, {}, 101);
  const auto sealed = descriptor(fixture.sealed_path, 7,
                                 JournalSegmentState::Sealed, digest(91));
  const auto active =
      descriptor(fixture.active_path, 8, JournalSegmentState::Active,
                 sealed.content_digest);
  fixture.identity.catalog = JournalSegmentCatalog{10, {sealed, active}};
  const auto artifact =
      JournalSegmentCatalogCodec::artifact_digest(fixture.identity.catalog);
  assert(artifact);
  fixture.identity.artifact_digest = *artifact;

  const auto snapshot =
      CompleteSnapshotFile::restore(fixture.snapshot_path, limits());
  assert(snapshot && snapshot->source);
  fixture.manifest.snapshot_journal_sequence = 100;
  fixture.manifest.next_journal_sequence = 101;
  fixture.manifest.journal_committed_bytes = sealed.committed_bytes;
  fixture.manifest.source = *snapshot->source;
  fixture.manifest.snapshot_artifact_digest = snapshot->artifact_digest;
  fixture.manifest.journal_prefix_digest = sealed.content_digest;
  fixture.manifest.segment_catalog = SegmentCatalogBinding{
      fixture.identity.catalog.generation, sealed.segment_id,
      fixture.identity.artifact_digest};
  write_segment(fixture.active_path, tail, 101, false);
  return fixture;
}

void cleanup(const Fixture &fixture) {
  std::filesystem::remove(fixture.snapshot_path);
  std::filesystem::remove(fixture.sealed_path);
  std::filesystem::remove(fixture.active_path);
  std::filesystem::remove(segment_path(fixture.base, 9));
  std::filesystem::remove(fixture.base + SegmentedRuntimeHandoff::guard_suffix);
}

void remove_retained_artifacts(const std::string &path,
                               std::size_t backup_count = 2) {
  std::filesystem::remove(path);
  std::filesystem::remove(path + ".tmp");
  for (std::size_t index = 1; index <= backup_count; ++index)
    std::filesystem::remove(path + ".bak." + std::to_string(index));
}

class FailOperation final : public core::IPersistenceBoundaryObserver {
public:
  explicit FailOperation(core::PersistenceOperation target) : target_(target) {}

  void reached(core::PersistenceBoundary) noexcept override {}
  bool fail(core::PersistenceOperation operation) noexcept override {
    if (!triggered_ && operation == target_) {
      triggered_ = true;
      return true;
    }
    return false;
  }
  [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
  core::PersistenceOperation target_;
  bool triggered_ = false;
};

void test_snapshot_and_segmented_tail_restore_transactionally() {
  const auto fixture = make_fixture("success", successful_tail());
  const auto result = TransactionalRestart::restore_segmented(
      fixture.snapshot_path, fixture.manifest, fixture.identity, fixture.base,
      limits());
  assert(result && result.segmented_journal_scan &&
         result.segmented_journal_scan->replay_completed);
  assert(result.state->snapshot_journal_sequence == 100 &&
         result.state->last_journal_sequence == 103);
  assert(result.state->journal_events_skipped == 2 &&
         result.state->journal_events_applied == 3);
  assert(result.state->engine->get_order_shares(100) == 40);
  assert(result.state->engine->get_order_shares(200) == 25);
  assert(result.state->engine->state_digest() == result.state->state_digest);
  cleanup(fixture);
}

void test_authority_and_lease_failures_expose_no_state() {
  auto fixture = make_fixture("authority", successful_tail());
  {
    JournalFileWriter exclusive(fixture.active_path, {}, JournalSyncMode::None);
    assert(exclusive.is_open());
    const auto result = TransactionalRestart::restore_segmented(
        fixture.snapshot_path, fixture.manifest, fixture.identity, fixture.base,
        limits());
    assert(!result && !result.state && result.segmented_journal_scan &&
           result.status == RestartStatus::JournalInvalid &&
           result.segmented_journal_scan->status ==
               SegmentedJournalStatus::LeaseUnavailable);
  }

  auto bad_manifest = fixture.manifest;
  bad_manifest.snapshot_artifact_digest[0] ^= 1;
  auto result = TransactionalRestart::restore_segmented(
      fixture.snapshot_path, bad_manifest, fixture.identity, fixture.base,
      limits());
  assert(!result && !result.state &&
         result.status == RestartStatus::ManifestMismatch);

  auto bad_identity = fixture.identity;
  bad_identity.artifact_digest[0] ^= 1;
  result = TransactionalRestart::restore_segmented(
      fixture.snapshot_path, fixture.manifest, bad_identity, fixture.base,
      limits());
  assert(!result && !result.state && result.segmented_journal_scan &&
         result.status == RestartStatus::ManifestMismatch &&
         result.segmented_journal_scan->status ==
             SegmentedJournalStatus::CatalogInvalid);

  std::filesystem::remove(fixture.active_path);
  result = TransactionalRestart::restore_segmented(
      fixture.snapshot_path, fixture.manifest, fixture.identity, fixture.base,
      limits());
  assert(!result && !result.state && result.segmented_journal_scan &&
         result.status == RestartStatus::JournalInvalid &&
         result.segmented_journal_scan->status ==
             SegmentedJournalStatus::LeaseUnavailable);
  cleanup(fixture);
}

void test_apply_failure_discards_private_state() {
  const std::vector<NormalizedEvent> bad_tail{
      {context(4, VenueInstrumentId{77}),
       CancelOrderEvent{OrderId{999}, Quantity{1}}}};
  const auto fixture = make_fixture("apply", bad_tail);
  const auto result = TransactionalRestart::restore_segmented(
      fixture.snapshot_path, fixture.manifest, fixture.identity, fixture.base,
      limits());
  assert(!result && !result.state && result.segmented_journal_scan &&
         result.status == RestartStatus::ApplyRejected &&
         result.failed_journal_sequence == 101 &&
         result.transition_error == ErrorCode::UnknownOrder);
  cleanup(fixture);
}

void test_retained_authority_selects_one_exact_artifact_set() {
  const auto fixture = make_fixture("retained", successful_tail());
  const auto primary_manifest = fixture.base + ".manifest.primary";
  const auto retained_manifest = fixture.base + ".manifest.retained";
  const auto primary_snapshot = fixture.base + ".snapshot.primary";
  const auto primary_catalog = fixture.base + ".catalog.primary";
  const auto retained_catalog = fixture.base + ".catalog.retained";

  auto mismatched_manifest = fixture.manifest;
  mismatched_manifest.snapshot_artifact_digest[0] ^= 1;
  assert(core::PersistenceManifestFile::write(primary_manifest,
                                              mismatched_manifest, 1));
  assert(core::PersistenceManifestFile::write(retained_manifest,
                                              fixture.manifest, 1));

  std::filesystem::copy_file(fixture.snapshot_path, primary_snapshot,
                             std::filesystem::copy_options::overwrite_existing);
  {
    std::fstream corrupt(primary_snapshot,
                         std::ios::binary | std::ios::in | std::ios::out);
    assert(corrupt);
    corrupt.seekg(-1, std::ios::end);
    char byte = 0;
    corrupt.read(&byte, 1);
    assert(corrupt);
    byte ^= 1;
    corrupt.seekp(-1, std::ios::end);
    corrupt.write(&byte, 1);
    corrupt.flush();
    assert(corrupt);
  }
  assert(!CompleteSnapshotFile::inspect_identity(primary_snapshot, limits()));
  const auto inspected =
      CompleteSnapshotFile::inspect_identity(fixture.snapshot_path, limits());
  assert(inspected && inspected->artifact_digest ==
                          fixture.manifest.snapshot_artifact_digest);

  auto unrelated = fixture.identity.catalog;
  ++unrelated.generation;
  assert(core::journal::JournalSegmentCatalogFile::write(primary_catalog,
                                                         unrelated, 1));
  assert(core::journal::JournalSegmentCatalogFile::write(
      retained_catalog, fixture.identity.catalog, 1));

  const std::vector<std::string> manifests{primary_manifest, retained_manifest};
  const std::vector<std::string> snapshots{primary_snapshot,
                                           fixture.snapshot_path};
  const std::vector<std::string> catalogs{primary_catalog, retained_catalog};
  const auto selected = SegmentedRestartAuthority::restore(
      manifests, snapshots, catalogs, fixture.base, limits());
  assert(selected && selected.attempted_authorities == 1);
  assert(selected.selected_manifest_path == retained_manifest);
  assert(selected.selected_snapshot_path == fixture.snapshot_path);
  assert(selected.selected_catalog_path == retained_catalog);
  assert(selected.selected_catalog_identity == fixture.identity);
  assert(selected.restart.state->last_journal_sequence == 103);

  std::vector<std::string> excessive(
      SegmentedRestartAuthority::maximum_candidates + 1, retained_manifest);
  const auto rejected = SegmentedRestartAuthority::restore(
      excessive, snapshots, catalogs, fixture.base, limits());
  assert(!rejected &&
         rejected.status ==
             SegmentedRestartAuthorityStatus::ConfigurationInvalid);

  for (const auto &path :
       {primary_manifest, retained_manifest, primary_snapshot, primary_catalog,
        retained_catalog}) {
    std::filesystem::remove(path);
    std::filesystem::remove(path + ".tmp");
  }
  cleanup(fixture);
}

void test_authority_reports_restart_failure_without_fallback_state() {
  const auto fixture = make_fixture("authority_failure", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.authority";
  const auto catalog_path = fixture.base + ".catalog.authority";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 1));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 1));
  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{catalog_path};
  {
    JournalFileWriter exclusive(fixture.active_path, {}, JournalSyncMode::None);
    assert(exclusive.is_open());
    const auto failed = SegmentedRestartAuthority::restore(
        manifests, snapshots, catalogs, fixture.base, limits());
    assert(!failed && !failed.restart.state &&
           failed.status == SegmentedRestartAuthorityStatus::RestartFailed &&
           failed.attempted_authorities == 1 &&
           failed.restart.status == RestartStatus::JournalInvalid);
  }
  const std::vector<std::string> missing_catalog{fixture.base + ".missing"};
  const auto incoherent = SegmentedRestartAuthority::restore(
      manifests, snapshots, missing_catalog, fixture.base, limits());
  assert(!incoherent &&
         incoherent.status ==
             SegmentedRestartAuthorityStatus::NoCoherentArtifactSet);

  std::filesystem::remove(manifest_path);
  std::filesystem::remove(catalog_path);
  cleanup(fixture);
}

void test_coordinated_handoff_owns_the_active_writer() {
  const auto fixture = make_fixture("handoff", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.handoff";
  const auto catalog_path = fixture.base + ".catalog.handoff";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 1));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 1));
  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(handoff && handoff.ownership->active_segment_id() == 8);
    assert(handoff.ownership->active_segment_path() == fixture.active_path);
    assert(handoff.ownership->writer().last_journal_sequence() == 103);
    assert(handoff.authority.restart.state->last_journal_sequence == 103);

    const auto competing = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(!competing &&
           competing.status ==
               SegmentedRuntimeHandoffStatus::OwnershipUnavailable);
    JournalFileWriter direct(fixture.active_path, {}, JournalSyncMode::None);
    assert(!direct.is_open());

    AdapterExtensionEvent extension{};
    extension.type_code = 43;
    const std::vector<NormalizedEvent> appended{
        {context(7, VenueInstrumentId{77}), extension}};
    assert(handoff.ownership->writer().append(appended, 104));
  }

  const auto scan = JournalFileScanner::scan(fixture.active_path);
  assert(scan.status == JournalScanStatus::Complete &&
         scan.last_journal_sequence == 104);
  {
    const auto reacquired = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(reacquired &&
           reacquired.authority.restart.state->last_journal_sequence == 104 &&
           reacquired.ownership->writer().last_journal_sequence() == 104);
  }

  std::filesystem::remove(manifest_path);
  std::filesystem::remove(catalog_path);
  std::filesystem::remove(fixture.base + SegmentedRuntimeHandoff::guard_suffix);
  cleanup(fixture);
}

void test_segmented_committer_owns_state_writer_and_failure_boundary() {
  const auto fixture = make_fixture("committer", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.committer";
  const auto catalog_path = fixture.base + ".catalog.committer";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 1));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 1));
  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.ready() && committer.engine() && committer.directory());
    assert(committer.active_segment_id() == 8);
    assert(committer.active_segment_path() == fixture.active_path);
    assert(committer.next_journal_sequence() == 104);
    assert(committer.last_journal_sequence() == 103);

    AdapterExtensionEvent extension{};
    extension.type_code = 43;
    const NormalizedEvent accepted{context(7, VenueInstrumentId{77}),
                                   extension};
    const auto applied =
        committer.engine()->apply_with_commit(accepted, committer);
    assert(applied.status() == TransitionStatus::Ignored);
    assert(committer.committed_events() == 1);
    assert(committer.last_journal_sequence() == 104);
    assert(committer.next_journal_sequence() == 105);

    const auto competing = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(!competing &&
           competing.status ==
               SegmentedRuntimeHandoffStatus::OwnershipUnavailable);

    auto foreign_context = context(8, VenueInstrumentId{77});
    foreign_context.source.channel_id = ChannelId{99};
    extension.type_code = 44;
    const NormalizedEvent foreign{foreign_context, extension};
    const auto failed =
        committer.engine()->apply_with_commit(foreign, committer);
    assert(failed.status() == TransitionStatus::Quarantined);
    assert(failed.error() == ErrorCode::PersistenceFailure);
    assert(committer.failed() &&
           committer.status() == core::JournalCommitterStatus::Failed);
    assert(committer.committed_events() == 1);
    assert(committer.last_journal_sequence() == 104);
    assert(committer.next_journal_sequence() == 105);
    assert(!committer.commit(accepted));
  }

  const auto scan = JournalFileScanner::scan(fixture.active_path);
  assert(scan.status == JournalScanStatus::Complete &&
         scan.last_journal_sequence == 104 && scan.event_count == 4);
  {
    const auto reacquired = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(reacquired &&
           reacquired.authority.restart.state->last_journal_sequence == 104);
  }

  std::filesystem::remove(manifest_path);
  std::filesystem::remove(catalog_path);
  cleanup(fixture);
}

void test_segmented_committer_enforces_empty_active_continuation() {
  {
    core::SegmentedRuntimeHandoffResult invalid;
    SegmentedJournalEventCommitter rejected(std::move(invalid));
    assert(!rejected.ready());
    assert(rejected.status() ==
           core::JournalCommitterStatus::WriterUnavailable);
    assert(rejected.handoff_status() ==
           SegmentedRuntimeHandoffStatus::ConfigurationInvalid);
  }

  const auto fixture = make_fixture("empty_committer", {});
  const auto manifest_path = fixture.base + ".manifest.empty";
  const auto catalog_path = fixture.base + ".catalog.empty";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 1));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 1));
  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.ready());
    assert(!committer.last_journal_sequence());
    assert(committer.next_journal_sequence() == 101);
    assert(
        !committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
    assert(committer.ready());
    assert(committer.rotation_preparation_status() ==
           SegmentedRotationPreparationStatus::ActiveSegmentEmpty);
    AdapterExtensionEvent extension{};
    extension.type_code = 43;
    assert(committer.commit({context(7, VenueInstrumentId{77}), extension}));
    assert(committer.last_journal_sequence() == 101);
  }

  const auto scan = JournalFileScanner::scan(fixture.active_path);
  assert(scan.status == JournalScanStatus::Complete && scan.event_count == 1 &&
         scan.first_journal_sequence == 101 &&
         scan.last_journal_sequence == 101);
  std::filesystem::remove(manifest_path);
  std::filesystem::remove(catalog_path);
  cleanup(fixture);
}

void test_rotation_preparation_seals_without_publishing_authority() {
  const auto fixture = make_fixture("rotation_prepare", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.rotation";
  const auto catalog_path = fixture.base + ".catalog.rotation";
  const auto successor_path = segment_path(fixture.base, 9);
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 1));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 1));
  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{catalog_path};

  auto prepare_once = [&] {
    auto handoff = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.ready() && committer.next_journal_sequence() == 104);
    assert(committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
    assert(!committer.ready());
    assert(committer.status() ==
           core::JournalCommitterStatus::RotationPrepared);
    assert(committer.rotation_preparation_status() ==
           SegmentedRotationPreparationStatus::Prepared);
    assert(committer.active_segment_id() == 9);
    assert(committer.active_segment_path() == successor_path);
    assert(!committer.last_journal_sequence());
    assert(committer.next_journal_sequence() == 104);
    const auto *prepared = committer.prepared_catalog_identity();
    assert(prepared && prepared->catalog.generation == 11 &&
           prepared->catalog.segments.size() == 3);
    const auto &sealed = prepared->catalog.segments[1];
    const auto &successor = prepared->catalog.segments[2];
    assert(sealed.segment_id == 8 &&
           sealed.state == JournalSegmentState::Sealed &&
           sealed.event_count == 3 && sealed.first_journal_sequence == 101 &&
           sealed.last_journal_sequence == 103);
    assert(successor.segment_id == 9 &&
           successor.state == JournalSegmentState::Active &&
           successor.event_count == 0 &&
           successor.previous_segment_digest == sealed.content_digest);
    const auto recomputed =
        JournalSegmentCatalogCodec::artifact_digest(prepared->catalog);
    assert(recomputed && *recomputed == prepared->artifact_digest);
    assert(!committer.commit(
        {context(7, VenueInstrumentId{77}), AdapterExtensionEvent{}}));

    const auto competing = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(!competing &&
           competing.status ==
               SegmentedRuntimeHandoffStatus::OwnershipUnavailable);
  };

  prepare_once();
  auto old_scan = JournalFileScanner::scan(fixture.active_path);
  auto successor_scan = JournalFileScanner::scan(successor_path);
  assert(old_scan.status == JournalScanStatus::Complete &&
         old_scan.last_journal_sequence == 103);
  assert(successor_scan.status == JournalScanStatus::Complete &&
         successor_scan.event_count == 0);

  // The old catalog remains the sole authority. An interrupted preparation
  // therefore restarts on segment 8 and may safely adopt the empty orphan.
  {
    const auto old_authority = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(old_authority && old_authority.ownership->active_segment_id() == 8 &&
           old_authority.authority.restart.state->last_journal_sequence == 103);
  }
  prepare_once();

  AdapterExtensionEvent orphan_extension{};
  orphan_extension.type_code = 45;
  write_segment(successor_path,
                {{context(7, VenueInstrumentId{77}), orphan_extension}}, 104,
                false);
  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.ready());
    assert(
        !committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
    assert(committer.failed());
    assert(committer.rotation_preparation_status() ==
           SegmentedRotationPreparationStatus::SuccessorUnavailable);
    assert(!committer.prepared_catalog_identity());
  }
  {
    const auto old_authority = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(old_authority && old_authority.ownership->active_segment_id() == 8 &&
           old_authority.authority.restart.state->last_journal_sequence == 103);
  }

  std::filesystem::remove(manifest_path);
  std::filesystem::remove(catalog_path);
  cleanup(fixture);
}

void test_rotation_authority_publication_resumes_on_the_successor() {
  const auto fixture = make_fixture("rotation_publish", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.publish";
  const auto catalog_path = fixture.base + ".catalog.publish";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 2));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 2));
  const std::vector<std::string> old_manifests{manifest_path};
  const std::vector<std::string> old_snapshots{fixture.snapshot_path};
  const std::vector<std::string> old_catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        old_manifests, old_snapshots, old_catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
    assert(committer.publish_prepared_rotation(
        fixture.snapshot_path, catalog_path, manifest_path, fixture.base,
        limits(), {}, 2, JournalSyncMode::None));
    assert(committer.ready());
    assert(committer.rotation_publication_status() ==
           SegmentedRotationPublicationStatus::Published);
    assert(!committer.prepared_catalog_identity());
    assert(committer.published_manifest());
    assert(committer.published_manifest()->snapshot_journal_sequence == 103);
    assert(committer.published_manifest()->next_journal_sequence == 104);
    assert(committer.published_manifest()->segment_catalog);
    assert(committer.published_manifest()
               ->segment_catalog->checkpoint_segment_id == 8);
    assert(committer.active_segment_id() == 9);
    assert(committer.next_journal_sequence() == 104);

    AdapterExtensionEvent extension{};
    extension.type_code = 46;
    const auto committed = committer.engine()->apply_with_commit(
        {context(7, VenueInstrumentId{77}), extension}, committer);
    assert(committed.status() == TransitionStatus::Ignored);
    assert(committer.last_journal_sequence() == 104);
    assert(committer.next_journal_sequence() == 105);
  }

  assert(std::filesystem::exists(fixture.snapshot_path + ".bak.1"));
  assert(std::filesystem::exists(catalog_path + ".bak.1"));
  assert(std::filesystem::exists(manifest_path + ".bak.1"));
  const std::vector<std::string> manifests{manifest_path,
                                           manifest_path + ".bak.1"};
  const std::vector<std::string> snapshots{fixture.snapshot_path,
                                           fixture.snapshot_path + ".bak.1"};
  const std::vector<std::string> catalogs{catalog_path,
                                          catalog_path + ".bak.1"};
  {
    const auto restarted = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(restarted && restarted.ownership->active_segment_id() == 9);
    assert(restarted.authority.selected_checkpoint_sequence == 103);
    assert(restarted.authority.restart.state->last_journal_sequence == 104);
    assert(restarted.authority.selected_catalog_identity);
    assert(restarted.authority.selected_catalog_identity->catalog.generation ==
           11);
  }

  remove_retained_artifacts(manifest_path);
  remove_retained_artifacts(catalog_path);
  remove_retained_artifacts(fixture.snapshot_path);
  cleanup(fixture);
}

void test_manifest_switch_failure_preserves_the_old_authority() {
  const auto fixture = make_fixture("rotation_switch_fail", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.switch";
  const auto catalog_path = fixture.base + ".catalog.switch";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 2));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 2));
  const std::vector<std::string> old_manifests{manifest_path};
  const std::vector<std::string> old_snapshots{fixture.snapshot_path};
  const std::vector<std::string> old_catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        old_manifests, old_snapshots, old_catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
    FailOperation failure(core::PersistenceOperation::ManifestPublishRename);
    assert(!committer.publish_prepared_rotation(
        fixture.snapshot_path, catalog_path, manifest_path, fixture.base,
        limits(), {}, 2, JournalSyncMode::None, &failure));
    assert(failure.triggered());
    assert(committer.failed());
    assert(committer.rotation_publication_status() ==
           SegmentedRotationPublicationStatus::ManifestPublishFailed);
    assert(!committer.commit(
        {context(7, VenueInstrumentId{77}), AdapterExtensionEvent{}}));
  }

  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path,
                                           fixture.snapshot_path + ".bak.1"};
  const std::vector<std::string> catalogs{catalog_path,
                                          catalog_path + ".bak.1"};
  {
    const auto restarted = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(restarted && restarted.ownership->active_segment_id() == 8);
    assert(restarted.authority.selected_snapshot_path ==
           fixture.snapshot_path + ".bak.1");
    assert(restarted.authority.selected_catalog_path ==
           catalog_path + ".bak.1");
    assert(restarted.authority.restart.state->last_journal_sequence == 103);
  }

  remove_retained_artifacts(manifest_path);
  remove_retained_artifacts(catalog_path);
  remove_retained_artifacts(fixture.snapshot_path);
  cleanup(fixture);
}

void test_segmented_artifact_cleanup_is_guarded_and_fail_closed() {
  const auto fixture = make_fixture("artifact_cleanup", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.cleanup";
  const auto catalog_path = fixture.base + ".catalog.cleanup";
  const auto successor_path = segment_path(fixture.base, 9);
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 1));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 1));
  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{catalog_path};

  const auto write_temporary = [](const std::string &path,
                                  std::string_view bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    assert(stream);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    assert(stream);
  };

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.ready());

    write_temporary(fixture.snapshot_path + ".tmp", "snapshot-staging");
    write_temporary(catalog_path + ".tmp", "catalog-staging");
    write_temporary(manifest_path + ".tmp", "manifest-staging");
    write_temporary(successor_path, {});
    const auto removed = SegmentedArtifactCleanup::cleanup(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base);
    assert(removed && removed.status == SegmentedCleanupStatus::Complete);
    assert(removed.removed_count == 4 && removed.refused_count == 0);
    assert(removed.artifacts[0].kind ==
               SegmentedCleanupArtifactKind::SnapshotTemporary &&
           removed.artifacts[0].disposition ==
               SegmentedCleanupDisposition::Removed &&
           removed.artifacts[0].observed_bytes == 16);
    assert(removed.artifacts[1].kind ==
               SegmentedCleanupArtifactKind::CatalogTemporary &&
           removed.artifacts[1].disposition ==
               SegmentedCleanupDisposition::Removed);
    assert(removed.artifacts[2].kind ==
               SegmentedCleanupArtifactKind::ManifestTemporary &&
           removed.artifacts[2].disposition ==
               SegmentedCleanupDisposition::Removed);
    assert(removed.artifacts[3].kind ==
               SegmentedCleanupArtifactKind::OrphanSuccessor &&
           removed.artifacts[3].disposition ==
               SegmentedCleanupDisposition::Removed &&
           removed.artifacts[3].observed_bytes == 0);
    assert(committer.ready());

    const auto idempotent = SegmentedArtifactCleanup::cleanup(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base);
    assert(idempotent && idempotent.removed_count == 0 &&
           idempotent.refused_count == 0);
    for (const auto &record : idempotent.artifacts)
      assert(record.disposition == SegmentedCleanupDisposition::Absent);

    const auto aliased = SegmentedArtifactCleanup::cleanup(
        committer, fixture.active_path, catalog_path, manifest_path,
        fixture.base);
    assert(!aliased &&
           aliased.status == SegmentedCleanupStatus::ConfigurationInvalid);
    assert(committer.ready());

    std::filesystem::create_symlink(fixture.snapshot_path,
                                    manifest_path + ".tmp");
    const auto symbolic = SegmentedArtifactCleanup::cleanup(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base);
    assert(!symbolic && symbolic.status == SegmentedCleanupStatus::Partial);
    assert(symbolic.artifacts[2].disposition ==
           SegmentedCleanupDisposition::UnsafeTypeRefused);
    assert(std::filesystem::is_symlink(manifest_path + ".tmp"));
    std::filesystem::remove(manifest_path + ".tmp");

    write_temporary(successor_path, "unknown");
    const auto non_empty = SegmentedArtifactCleanup::cleanup(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base);
    assert(!non_empty && non_empty.status == SegmentedCleanupStatus::Partial);
    assert(non_empty.artifacts[3].disposition ==
               SegmentedCleanupDisposition::NonEmptyRefused &&
           non_empty.artifacts[3].observed_bytes == 7);
    assert(std::filesystem::file_size(successor_path) == 7);
    std::filesystem::remove(successor_path);

    {
      JournalFileWriter locked_successor(successor_path, {},
                                         JournalSyncMode::None);
      assert(locked_successor.is_open() &&
             locked_successor.committed_bytes() == 0);
      const auto locked = SegmentedArtifactCleanup::cleanup(
          committer, fixture.snapshot_path, catalog_path, manifest_path,
          fixture.base);
      assert(!locked && locked.status == SegmentedCleanupStatus::Partial);
      assert(locked.artifacts[3].disposition ==
             SegmentedCleanupDisposition::OwnershipUnavailable);
      assert(std::filesystem::exists(successor_path));
    }
    std::filesystem::remove(successor_path);

    AdapterExtensionEvent extension{};
    extension.type_code = 47;
    const auto committed = committer.engine()->apply_with_commit(
        {context(7, VenueInstrumentId{77}), extension}, committer);
    assert(committed.status() == TransitionStatus::Ignored);
    assert(committer.ready() && committer.last_journal_sequence() == 104);

    const auto competing = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(!competing &&
           competing.status ==
               SegmentedRuntimeHandoffStatus::OwnershipUnavailable);
  }

  {
    const auto restarted = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(restarted && restarted.ownership->active_segment_id() == 8);
    assert(restarted.authority.restart.state->last_journal_sequence == 104);
  }

  remove_retained_artifacts(manifest_path);
  remove_retained_artifacts(catalog_path);
  cleanup(fixture);
}

void test_retention_pruning_preserves_cross_suffix_authority() {
  const auto fixture = make_fixture("retention_prune", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.retention";
  const auto catalog_path = fixture.base + ".catalog.retention";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 4));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 4));
  const std::vector<std::string> initial_manifests{manifest_path};
  const std::vector<std::string> initial_snapshots{fixture.snapshot_path};
  const std::vector<std::string> initial_catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        initial_manifests, initial_snapshots, initial_catalogs, fixture.base,
        limits(), {}, JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.ready());

    for (std::uint8_t round = 0; round < 4; ++round) {
      if (round != 0) {
        AdapterExtensionEvent extension{};
        extension.type_code = static_cast<std::uint8_t>(50 + round);
        const auto committed = committer.engine()->apply_with_commit(
            {context(7 + round, VenueInstrumentId{77}), extension}, committer);
        assert(committed.status() == TransitionStatus::Ignored);
      }
      assert(
          committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
      assert(committer.publish_prepared_rotation(
          fixture.snapshot_path, catalog_path, manifest_path, fixture.base,
          limits(), {}, 4, JournalSyncMode::None));
      assert(committer.ready());
    }
    assert(committer.active_segment_id() == 12);
    assert(committer.next_journal_sequence() == 107);

    const auto retained_manifest =
        core::PersistenceManifestFile::restore(manifest_path + ".bak.2");
    const auto retained_snapshot = CompleteSnapshotFile::inspect_identity(
        fixture.snapshot_path + ".bak.2", limits());
    const auto retained_catalog =
        core::journal::JournalSegmentCatalogFile::restore_identity(
            catalog_path + ".bak.2");
    assert(retained_manifest && retained_manifest->segment_catalog &&
           retained_snapshot && retained_catalog);
    assert(retained_snapshot->artifact_digest ==
           retained_manifest->snapshot_artifact_digest);
    assert(core::manifest_authorizes_segment_catalog(*retained_manifest,
                                                     *retained_catalog));

    std::filesystem::copy_file(
        fixture.snapshot_path + ".bak.2", fixture.snapshot_path + ".bak.3",
        std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(
        catalog_path + ".bak.2", catalog_path + ".bak.3",
        std::filesystem::copy_options::overwrite_existing);
    std::filesystem::remove(fixture.snapshot_path + ".bak.2");
    std::filesystem::remove(catalog_path + ".bak.2");

    const auto pruned = SegmentedArtifactCleanup::prune_retained(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base, limits(), {}, 2, JournalSyncMode::None);
    assert(pruned && pruned.status == SegmentedRetentionPruneStatus::Complete);
    assert(pruned.removed_count == 4 && pruned.retained_dependency_count == 2 &&
           pruned.refused_count == 0);
    const auto disposition = [&](SegmentedRetentionArtifactKind kind,
                                 std::size_t index) {
      const auto found = std::find_if(
          pruned.artifacts.begin(), pruned.artifacts.end(),
          [&](const auto &record) {
            return record.kind == kind && record.backup_index == index;
          });
      assert(found != pruned.artifacts.end());
      return found->disposition;
    };
    assert(disposition(SegmentedRetentionArtifactKind::ManifestBackup, 3) ==
           SegmentedCleanupDisposition::Removed);
    assert(disposition(SegmentedRetentionArtifactKind::ManifestBackup, 4) ==
           SegmentedCleanupDisposition::Removed);
    assert(disposition(SegmentedRetentionArtifactKind::SnapshotBackup, 3) ==
           SegmentedCleanupDisposition::RequiredByRetainedAuthority);
    assert(disposition(SegmentedRetentionArtifactKind::CatalogBackup, 3) ==
           SegmentedCleanupDisposition::RequiredByRetainedAuthority);
    assert(disposition(SegmentedRetentionArtifactKind::SnapshotBackup, 4) ==
           SegmentedCleanupDisposition::Removed);
    assert(disposition(SegmentedRetentionArtifactKind::CatalogBackup, 4) ==
           SegmentedCleanupDisposition::Removed);
    assert(std::filesystem::exists(fixture.snapshot_path + ".bak.3"));
    assert(std::filesystem::exists(catalog_path + ".bak.3"));
    assert(!std::filesystem::exists(manifest_path + ".bak.3"));
    assert(!std::filesystem::exists(manifest_path + ".bak.4"));
    assert(!std::filesystem::exists(fixture.snapshot_path + ".bak.4"));
    assert(!std::filesystem::exists(catalog_path + ".bak.4"));
    assert(committer.ready());

    const auto aliased = SegmentedArtifactCleanup::prune_retained(
        committer, fixture.active_path, catalog_path, manifest_path,
        fixture.base, limits(), {}, 2, JournalSyncMode::None);
    assert(!aliased && aliased.status ==
                           SegmentedRetentionPruneStatus::ConfigurationInvalid);
    assert(committer.ready());

    std::filesystem::create_symlink(fixture.snapshot_path,
                                    manifest_path + ".bak.4");
    const auto refused = SegmentedArtifactCleanup::prune_retained(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base, limits(), {}, 2, JournalSyncMode::None);
    assert(!refused &&
           refused.status == SegmentedRetentionPruneStatus::Partial);
    const auto unsafe = std::find_if(
        refused.artifacts.begin(), refused.artifacts.end(),
        [&](const auto &record) {
          return record.kind ==
                     SegmentedRetentionArtifactKind::ManifestBackup &&
                 record.backup_index == 4;
        });
    assert(unsafe != refused.artifacts.end() &&
           unsafe->disposition ==
               SegmentedCleanupDisposition::UnsafeTypeRefused);
    assert(committer.ready());
    std::filesystem::remove(manifest_path + ".bak.4");

    AdapterExtensionEvent extension{};
    extension.type_code = 55;
    const auto committed = committer.engine()->apply_with_commit(
        {context(11, VenueInstrumentId{77}), extension}, committer);
    assert(committed.status() == TransitionStatus::Ignored);
    assert(committer.ready() && committer.last_journal_sequence() == 107);
  }

  const std::vector<std::string> manifests{
      manifest_path, manifest_path + ".bak.1", manifest_path + ".bak.2"};
  const std::vector<std::string> snapshots{
      fixture.snapshot_path, fixture.snapshot_path + ".bak.1",
      fixture.snapshot_path + ".bak.2", fixture.snapshot_path + ".bak.3"};
  const std::vector<std::string> catalogs{catalog_path, catalog_path + ".bak.1",
                                          catalog_path + ".bak.2",
                                          catalog_path + ".bak.3"};
  {
    const auto current = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(current && current.ownership->active_segment_id() == 12);
    assert(current.authority.restart.state->last_journal_sequence == 107);
  }
  {
    const std::vector<std::string> retained_manifests{manifest_path + ".bak.2"};
    const std::vector<std::string> retained_snapshots{fixture.snapshot_path +
                                                      ".bak.3"};
    const std::vector<std::string> retained_catalogs{catalog_path + ".bak.3"};
    const auto retained = SegmentedRuntimeHandoff::restore(
        retained_manifests, retained_snapshots, retained_catalogs, fixture.base,
        limits(), {}, JournalSyncMode::None);
    assert(retained && retained.ownership->active_segment_id() == 10);
    assert(retained.authority.restart.state->last_journal_sequence == 105);
  }

  remove_retained_artifacts(manifest_path, 4);
  remove_retained_artifacts(catalog_path, 4);
  remove_retained_artifacts(fixture.snapshot_path, 4);
  for (std::uint64_t id = 9; id <= 12; ++id)
    std::filesystem::remove(segment_path(fixture.base, id));
  cleanup(fixture);
}

void test_catalog_compaction_publishes_a_checkpoint_rooted_authority() {
  const auto fixture = make_fixture("catalog_compact", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.compact";
  const auto catalog_path = fixture.base + ".catalog.compact";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 2));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 2));
  const std::vector<std::string> initial_manifests{manifest_path};
  const std::vector<std::string> initial_snapshots{fixture.snapshot_path};
  const std::vector<std::string> initial_catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        initial_manifests, initial_snapshots, initial_catalogs, fixture.base,
        limits(), {}, JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.ready());
    const auto unnecessary = SegmentedCatalogCompactor::compact(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base, limits(), {}, 2, JournalSyncMode::None);
    assert(!unnecessary &&
           unnecessary.status == SegmentedCatalogCompactionStatus::NotNeeded);
    assert(unnecessary.previous_segment_count == 2);
    assert(committer.ready());

    for (std::uint8_t round = 0; round < 2; ++round) {
      if (round != 0) {
        AdapterExtensionEvent extension{};
        extension.type_code = 61;
        const auto committed = committer.engine()->apply_with_commit(
            {context(8, VenueInstrumentId{77}), extension}, committer);
        assert(committed.status() == TransitionStatus::Ignored);
      }
      assert(
          committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
      assert(committer.publish_prepared_rotation(
          fixture.snapshot_path, catalog_path, manifest_path, fixture.base,
          limits(), {}, 2, JournalSyncMode::None));
    }
    assert(committer.ready() && committer.active_segment_id() == 10);
    assert(committer.next_journal_sequence() == 105);

    const auto compacted = SegmentedCatalogCompactor::compact(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base, limits(), {}, 2, JournalSyncMode::None);
    assert(compacted &&
           compacted.status == SegmentedCatalogCompactionStatus::Compacted);
    assert(compacted.previous_segment_count == 4 &&
           compacted.compacted_segment_count == 2);
    assert(compacted.compacted_catalog && compacted.published_manifest);
    assert(compacted.compacted_catalog->catalog.generation == 13);
    assert(compacted.compacted_catalog->catalog.segments.size() == 2);
    assert(compacted.compacted_catalog->catalog.segments.front().segment_id ==
           9);
    assert(compacted.compacted_catalog->catalog.segments.front().state ==
           JournalSegmentState::Sealed);
    assert(compacted.compacted_catalog->catalog.segments.back().segment_id ==
           10);
    assert(compacted.compacted_catalog->catalog.segments.back().state ==
           JournalSegmentState::Active);
    assert(compacted.published_manifest->segment_catalog);
    assert(compacted.published_manifest->segment_catalog->generation == 13);
    assert(
        compacted.published_manifest->segment_catalog->checkpoint_segment_id ==
        9);
    assert(committer.ready());
    for (std::uint64_t id = 7; id <= 10; ++id)
      assert(std::filesystem::exists(segment_path(fixture.base, id)));

    AdapterExtensionEvent extension{};
    extension.type_code = 62;
    const auto committed = committer.engine()->apply_with_commit(
        {context(9, VenueInstrumentId{77}), extension}, committer);
    assert(committed.status() == TransitionStatus::Ignored);
    assert(committer.ready() && committer.last_journal_sequence() == 105);
  }

  {
    const std::vector<std::string> manifests{manifest_path};
    const std::vector<std::string> snapshots{fixture.snapshot_path};
    const std::vector<std::string> catalogs{catalog_path};
    const auto current = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(current && current.ownership->active_segment_id() == 10);
    assert(current.authority.restart.state->last_journal_sequence == 105);
    assert(current.authority.selected_catalog_identity);
    assert(
        current.authority.selected_catalog_identity->catalog.segments.size() ==
        2);
  }
  {
    const std::vector<std::string> manifests{manifest_path + ".bak.1"};
    const std::vector<std::string> snapshots{fixture.snapshot_path};
    const std::vector<std::string> catalogs{catalog_path + ".bak.1"};
    const auto retained = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(retained && retained.ownership->active_segment_id() == 10);
    assert(retained.authority.restart.state->last_journal_sequence == 105);
    assert(retained.authority.selected_catalog_identity);
    assert(
        retained.authority.selected_catalog_identity->catalog.segments.size() ==
        4);
  }

  remove_retained_artifacts(manifest_path);
  remove_retained_artifacts(catalog_path);
  remove_retained_artifacts(fixture.snapshot_path);
  for (std::uint64_t id = 9; id <= 10; ++id)
    std::filesystem::remove(segment_path(fixture.base, id));
  cleanup(fixture);
}

void test_catalog_compaction_manifest_failure_preserves_full_catalog() {
  const auto fixture =
      make_fixture("catalog_compact_failure", successful_tail());
  const auto manifest_path = fixture.base + ".manifest.compact.failure";
  const auto catalog_path = fixture.base + ".catalog.compact.failure";
  assert(
      core::PersistenceManifestFile::write(manifest_path, fixture.manifest, 2));
  assert(core::journal::JournalSegmentCatalogFile::write(
      catalog_path, fixture.identity.catalog, 2));
  const std::vector<std::string> manifests{manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{catalog_path};

  {
    auto handoff = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    assert(committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
    assert(committer.publish_prepared_rotation(
        fixture.snapshot_path, catalog_path, manifest_path, fixture.base,
        limits(), {}, 2, JournalSyncMode::None));
    assert(committer.ready() && committer.active_segment_id() == 9);

    FailOperation failure(core::PersistenceOperation::ManifestPublishRename);
    const auto compacted = SegmentedCatalogCompactor::compact(
        committer, fixture.snapshot_path, catalog_path, manifest_path,
        fixture.base, limits(), {}, 2, JournalSyncMode::None, &failure);
    assert(failure.triggered());
    assert(!compacted &&
           compacted.status ==
               SegmentedCatalogCompactionStatus::ManifestPublishFailed);
    assert(compacted.previous_segment_count == 3);
    assert(committer.failed());
  }

  const std::vector<std::string> restart_catalogs{catalog_path,
                                                  catalog_path + ".bak.1"};
  {
    const auto restarted = SegmentedRuntimeHandoff::restore(
        manifests, snapshots, restart_catalogs, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(restarted && restarted.ownership->active_segment_id() == 9);
    assert(restarted.authority.selected_catalog_path ==
           catalog_path + ".bak.1");
    assert(restarted.authority.selected_catalog_identity);
    assert(restarted.authority.selected_catalog_identity->catalog.segments
               .size() == 3);
    assert(restarted.authority.restart.state->last_journal_sequence == 103);
  }
  for (std::uint64_t id = 7; id <= 9; ++id)
    assert(std::filesystem::exists(segment_path(fixture.base, id)));

  remove_retained_artifacts(manifest_path);
  remove_retained_artifacts(catalog_path);
  remove_retained_artifacts(fixture.snapshot_path);
  std::filesystem::remove(segment_path(fixture.base, 9));
  cleanup(fixture);
}

} // namespace

int main() {
  test_snapshot_and_segmented_tail_restore_transactionally();
  test_authority_and_lease_failures_expose_no_state();
  test_apply_failure_discards_private_state();
  test_retained_authority_selects_one_exact_artifact_set();
  test_authority_reports_restart_failure_without_fallback_state();
  test_coordinated_handoff_owns_the_active_writer();
  test_segmented_committer_owns_state_writer_and_failure_boundary();
  test_segmented_committer_enforces_empty_active_continuation();
  test_rotation_preparation_seals_without_publishing_authority();
  test_rotation_authority_publication_resumes_on_the_successor();
  test_manifest_switch_failure_preserves_the_old_authority();
  test_segmented_artifact_cleanup_is_guarded_and_fail_closed();
  test_retention_pruning_preserves_cross_suffix_authority();
  test_catalog_compaction_publishes_a_checkpoint_rooted_authority();
  test_catalog_compaction_manifest_failure_preserves_full_catalog();
  return 0;
}
