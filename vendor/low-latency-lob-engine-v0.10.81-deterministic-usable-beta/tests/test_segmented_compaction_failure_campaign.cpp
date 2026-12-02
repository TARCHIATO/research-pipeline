#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/SegmentedCatalogCompaction.h"
#include "core/SegmentedEventCommitter.h"

namespace {

using namespace lob::domain;
using core::CompleteSnapshotFile;
using core::CompleteSnapshotLimits;
using core::PersistenceBoundary;
using core::PersistenceManifest;
using core::PersistenceOperation;
using core::SegmentCatalogBinding;
using core::SegmentedCatalogCompactionStatus;
using core::SegmentedCatalogCompactor;
using core::SegmentedJournalEventCommitter;
using core::SegmentedRuntimeHandoff;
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
using lob::utils::Sha256;

SourceIdentity source() {
  const auto session = SessionId::from_text("SEGCMP0001");
  assert(session);
  return {FeedId{1}, ChannelId{2}, *session, TradingDay{20260830}};
}

SourceContext context(std::uint64_t sequence, std::uint32_t locate) {
  return {source(),
          FeedSequence{sequence},
          ExchangeTimestamp{sequence * 1000},
          std::nullopt,
          std::nullopt,
          VenueInstrumentId{locate},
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

std::string unique_base(const char *suffix, std::size_t index) {
#ifndef _WIN32
  const auto pid = static_cast<unsigned long long>(::getpid());
#else
  const auto pid = 0ULL;
#endif
  const auto nonce =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return (std::filesystem::temp_directory_path() /
          (std::string("lob_compaction_campaign_") + suffix + "_" +
           std::to_string(index) + "_" + std::to_string(pid) + "_" +
           std::to_string(nonce)))
      .string();
}

std::string segment_path(const std::string &base, std::uint64_t id) {
  const auto path = JournalSegmentLayout::path(base, id);
  assert(path);
  return *path;
}

std::vector<NormalizedEvent> history() {
  AdapterExtensionEvent first{};
  first.type_code = 41;
  AdapterExtensionEvent second{};
  second.type_code = 42;
  return {{context(10, 77), first}, {context(11, 77), second}};
}

std::vector<NormalizedEvent> tail() {
  return {
      {context(4, 77), CancelOrderEvent{OrderId{100}, Quantity{10}}},
      {context(5, 88),
       directory_event(InstrumentId{1}, VenueInstrumentId{88}, "NEXT")},
      {context(6, 88),
       AddOrderEvent{InstrumentId{1}, OrderId{200}, Side::Sell, Quantity{25},
                     price(20'000), std::nullopt}},
  };
}

void write_snapshot(const std::string &path) {
  LobEngine engine(16, 16, nullptr, 16, 16);
  protocol::StockDirectory directory;
  const char ticker[8] = {'B', 'A', 'S', 'E', ' ', ' ', ' ', ' '};
  assert(directory.register_instrument(77, ticker, 100, 0));
  assert(engine.apply({context(1, 77), directory_event()}).status() ==
         TransitionStatus::Applied);
  assert(engine
             .apply({context(2, 77),
                     SessionEvent{SessionEventCode::StartOfMarketHours}})
             .status() == TransitionStatus::Applied);
  assert(engine
             .apply({context(3, 77),
                     AddOrderEvent{InstrumentId{0}, OrderId{100}, Side::Buy,
                                   Quantity{50}, price(10'000), std::nullopt}})
             .status() == TransitionStatus::Applied);
  assert(CompleteSnapshotFile::write(path, engine, directory, 100, 2));
  assert(CompleteSnapshotFile::write(path, engine, directory, 100, 2));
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
  std::string catalog_path;
  std::string manifest_path;
};

void remove_retained(const std::string &path) {
  std::filesystem::remove(path);
  std::filesystem::remove(path + ".tmp");
  std::filesystem::remove(path + ".bak.1");
  std::filesystem::remove(path + ".bak.2");
}

void cleanup(const Fixture &fixture) {
  remove_retained(fixture.snapshot_path);
  remove_retained(fixture.catalog_path);
  remove_retained(fixture.manifest_path);
  for (std::uint64_t id = 7; id <= 9; ++id)
    std::filesystem::remove(segment_path(fixture.base, id));
  std::filesystem::remove(fixture.base + SegmentedRuntimeHandoff::guard_suffix);
}

Fixture make_fixture(const char *suffix, std::size_t index) {
  Fixture fixture;
  fixture.base = unique_base(suffix, index);
  fixture.snapshot_path = fixture.base + ".snapshot";
  fixture.catalog_path = fixture.base + ".catalog";
  fixture.manifest_path = fixture.base + ".manifest";
  cleanup(fixture);

  const auto sealed_path = segment_path(fixture.base, 7);
  const auto active_path = segment_path(fixture.base, 8);
  write_snapshot(fixture.snapshot_path);
  write_segment(sealed_path, history(), 99);
  write_segment(active_path, {}, 101);
  const auto sealed =
      descriptor(sealed_path, 7, JournalSegmentState::Sealed, digest(91));
  const auto active = descriptor(active_path, 8, JournalSegmentState::Active,
                                 sealed.content_digest);
  JournalSegmentCatalogIdentity identity;
  identity.catalog = JournalSegmentCatalog{10, {sealed, active}};
  const auto artifact =
      JournalSegmentCatalogCodec::artifact_digest(identity.catalog);
  assert(artifact);
  identity.artifact_digest = *artifact;

  const auto snapshot =
      CompleteSnapshotFile::restore(fixture.snapshot_path, limits());
  assert(snapshot && snapshot->source);
  PersistenceManifest manifest;
  manifest.snapshot_journal_sequence = 100;
  manifest.next_journal_sequence = 101;
  manifest.journal_committed_bytes = sealed.committed_bytes;
  manifest.source = *snapshot->source;
  manifest.snapshot_artifact_digest = snapshot->artifact_digest;
  manifest.journal_prefix_digest = sealed.content_digest;
  manifest.segment_catalog = SegmentCatalogBinding{
      identity.catalog.generation, sealed.segment_id, identity.artifact_digest};
  assert(core::journal::JournalSegmentCatalogFile::write(fixture.catalog_path,
                                                         identity.catalog, 2));
  assert(core::journal::JournalSegmentCatalogFile::write(fixture.catalog_path,
                                                         identity.catalog, 2));
  assert(
      core::PersistenceManifestFile::write(fixture.manifest_path, manifest, 2));
  assert(
      core::PersistenceManifestFile::write(fixture.manifest_path, manifest, 2));
  write_segment(active_path, tail(), 101, false);

  const std::vector<std::string> manifests{fixture.manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{fixture.catalog_path};
  auto handoff = SegmentedRuntimeHandoff::restore(
      manifests, snapshots, catalogs, fixture.base, limits(), {},
      JournalSyncMode::None);
  assert(handoff);
  SegmentedJournalEventCommitter committer(std::move(handoff));
  assert(committer.prepare_rotation(fixture.base, {}, JournalSyncMode::None));
  assert(committer.publish_prepared_rotation(
      fixture.snapshot_path, fixture.catalog_path, fixture.manifest_path,
      fixture.base, limits(), {}, 2, JournalSyncMode::None));
  assert(committer.ready() && committer.active_segment_id() == 9);
  return fixture;
}

template <typename Observer>
core::SegmentedCatalogCompactionResult compact(const Fixture &fixture,
                                               Observer *observer) {
  const std::vector<std::string> manifests{fixture.manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{fixture.catalog_path};
  auto handoff = SegmentedRuntimeHandoff::restore(
      manifests, snapshots, catalogs, fixture.base, limits(), {},
      JournalSyncMode::None);
  assert(handoff);
  SegmentedJournalEventCommitter committer(std::move(handoff));
  const auto result = SegmentedCatalogCompactor::compact(
      committer, fixture.snapshot_path, fixture.catalog_path,
      fixture.manifest_path, fixture.base, limits(), {}, 2,
      JournalSyncMode::None, observer);
  if (!result)
    assert(committer.failed());
  return result;
}

void verify_authority(const Fixture &fixture, bool expect_compact) {
  const std::vector<std::string> manifests{fixture.manifest_path,
                                           fixture.manifest_path + ".bak.1",
                                           fixture.manifest_path + ".bak.2"};
  const std::vector<std::string> snapshots{fixture.snapshot_path,
                                           fixture.snapshot_path + ".bak.1",
                                           fixture.snapshot_path + ".bak.2"};
  const std::vector<std::string> catalogs{fixture.catalog_path,
                                          fixture.catalog_path + ".bak.1",
                                          fixture.catalog_path + ".bak.2"};
  const auto restored = SegmentedRuntimeHandoff::restore(
      manifests, snapshots, catalogs, fixture.base, limits(), {},
      JournalSyncMode::None);
  assert(restored && restored.ownership->active_segment_id() == 9);
  assert(restored.authority.restart.state->last_journal_sequence == 103);
  assert(restored.authority.restart.state->engine->get_order_shares(100) == 40);
  assert(restored.authority.restart.state->engine->get_order_shares(200) == 25);
  assert(restored.authority.selected_catalog_identity);
  const auto &catalog = restored.authority.selected_catalog_identity->catalog;
  assert(catalog.generation == (expect_compact ? 12 : 11));
  assert(catalog.segments.size() == (expect_compact ? 2 : 3));
  assert(catalog.segments.back().segment_id == 9);
  if (expect_compact) {
    assert(catalog.segments.front().segment_id == 8);
    assert(restored.authority.selected_manifest_path == fixture.manifest_path);
    assert(restored.authority.selected_catalog_path == fixture.catalog_path);
  }
  for (std::uint64_t id = 7; id <= 9; ++id)
    assert(std::filesystem::exists(segment_path(fixture.base, id)));
}

class FailOperation final : public core::IPersistenceBoundaryObserver {
public:
  explicit FailOperation(PersistenceOperation target) : target_(target) {}
  void reached(PersistenceBoundary) noexcept override {}
  bool fail(PersistenceOperation operation) noexcept override {
    if (!triggered_ && operation == target_) {
      triggered_ = true;
      return true;
    }
    return false;
  }
  [[nodiscard]] bool triggered() const noexcept { return triggered_; }

private:
  PersistenceOperation target_;
  bool triggered_ = false;
};

#ifndef _WIN32
class ExitAtBoundary final : public core::IPersistenceBoundaryObserver {
public:
  explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}
  void reached(PersistenceBoundary boundary) noexcept override {
    if (boundary == target_)
      ::_exit(exit_code);
  }
  static constexpr int exit_code = 77;

private:
  PersistenceBoundary target_;
};

void test_compaction_process_crash_campaign() {
  struct Case final {
    PersistenceBoundary boundary;
    bool expect_compact;
  };
  constexpr std::array cases{
      Case{PersistenceBoundary::JournalCatalogTemporaryWritten, false},
      Case{PersistenceBoundary::JournalCatalogTemporarySynced, false},
      Case{PersistenceBoundary::JournalCatalogTemporaryClosed, false},
      Case{PersistenceBoundary::JournalCatalogBackupsRotated, false},
      Case{PersistenceBoundary::JournalCatalogPreviousCopied, false},
      Case{PersistenceBoundary::JournalCatalogBackupSynced, false},
      Case{PersistenceBoundary::JournalCatalogPublished, false},
      Case{PersistenceBoundary::JournalCatalogDirectorySynced, false},
      Case{PersistenceBoundary::ManifestTemporaryWritten, false},
      Case{PersistenceBoundary::ManifestTemporarySynced, false},
      Case{PersistenceBoundary::ManifestTemporaryClosed, false},
      Case{PersistenceBoundary::ManifestBackupsRotated, false},
      Case{PersistenceBoundary::ManifestPreviousCopied, false},
      Case{PersistenceBoundary::ManifestBackupSynced, false},
      Case{PersistenceBoundary::ManifestPublished, true},
      Case{PersistenceBoundary::ManifestDirectorySynced, true},
  };
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto fixture = make_fixture("crash", index);
    const pid_t child = ::fork();
    assert(child >= 0);
    if (child == 0) {
      ExitAtBoundary observer(cases[index].boundary);
      (void)compact(fixture, &observer);
      ::_exit(90);
    }
    int status = 0;
    assert(::waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status));
    assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
    verify_authority(fixture, cases[index].expect_compact);
    cleanup(fixture);
  }
}

void test_compaction_returned_failure_campaign() {
  struct Case final {
    PersistenceOperation operation;
    bool expect_compact;
    SegmentedCatalogCompactionStatus expected_status;
  };
  constexpr std::array cases{
      Case{PersistenceOperation::JournalCatalogTemporaryWrite, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogTemporarySync, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogTemporaryClose, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogBackupRotationRename, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogPreviousCopy, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogBackupSync, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogBackupClose, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogPublishRename, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogDirectorySync, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::JournalCatalogDirectoryClose, false,
           SegmentedCatalogCompactionStatus::CatalogPublishFailed},
      Case{PersistenceOperation::ManifestTemporaryWrite, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestTemporarySync, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestTemporaryClose, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestBackupRotationRename, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestPreviousCopy, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestBackupSync, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestBackupClose, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestPublishRename, false,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestDirectorySync, true,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
      Case{PersistenceOperation::ManifestDirectoryClose, true,
           SegmentedCatalogCompactionStatus::ManifestPublishFailed},
  };
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto fixture = make_fixture("returned", index);
    FailOperation observer(cases[index].operation);
    const auto result = compact(fixture, &observer);
    assert(observer.triggered());
    assert(!result && result.status == cases[index].expected_status);
    verify_authority(fixture, cases[index].expect_compact);
    cleanup(fixture);
  }
}
#endif

} // namespace

int main() {
#ifndef _WIN32
  test_compaction_process_crash_campaign();
  test_compaction_returned_failure_campaign();
#endif
  return 0;
}
