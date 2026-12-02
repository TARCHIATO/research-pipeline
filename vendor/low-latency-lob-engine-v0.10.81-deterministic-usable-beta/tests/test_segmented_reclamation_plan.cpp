#include <algorithm>
#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "core/SegmentedEventCommitter.h"
#include "core/SegmentedReclamationExecutor.h"
#include "core/SegmentedReclamationPlan.h"

namespace {

using namespace lob::domain;
using core::CompleteSnapshotFile;
using core::CompleteSnapshotLimits;
using core::PersistenceBoundary;
using core::PersistenceManifest;
using core::PersistenceOperation;
using core::SegmentCatalogBinding;
using core::SegmentedJournalEventCommitter;
using core::SegmentedReclamationBatchStatus;
using core::SegmentedReclamationDisposition;
using core::SegmentedReclamationExecutionStatus;
using core::SegmentedReclamationExecutor;
using core::SegmentedReclamationPlanner;
using core::SegmentedReclamationPlanResult;
using core::SegmentedReclamationPlanStatus;
using core::SegmentedReclamationPolicy;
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
  const auto session = SessionId::from_text("SEGPLAN001");
  assert(session);
  return {FeedId{1}, ChannelId{2}, *session, TradingDay{20260830}};
}

SourceContext context(std::uint64_t sequence) {
  return {source(),
          FeedSequence{sequence},
          ExchangeTimestamp{sequence * 1000},
          std::nullopt,
          std::nullopt,
          VenueInstrumentId{77},
          VenueTrackingNumber{9}};
}

Price price(std::int64_t value) {
  const auto parsed = Price::from(value, 4);
  assert(parsed);
  return *parsed;
}

InstrumentDirectoryEvent directory_event() {
  return {InstrumentId{0}, VenueInstrumentId{77}, *Symbol::from("BASE"), 4,
          Quantity{100}};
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
          (std::string("lob_reclamation_plan_") + suffix + "_" +
           std::to_string(pid) + "_" + std::to_string(nonce)))
      .string();
}

std::string segment_path(const std::string &base, std::uint64_t id) {
  const auto path = JournalSegmentLayout::path(base, id);
  assert(path);
  return *path;
}

std::vector<NormalizedEvent> extension_events(std::uint8_t first_type) {
  AdapterExtensionEvent first{};
  first.type_code = first_type;
  AdapterExtensionEvent second{};
  second.type_code = static_cast<std::uint8_t>(first_type + 1);
  return {{context(first_type), first}, {context(first_type + 1), second}};
}

void write_snapshot(const std::string &path) {
  LobEngine engine(16, 16, nullptr, 16, 16);
  protocol::StockDirectory directory;
  const char ticker[8] = {'B', 'A', 'S', 'E', ' ', ' ', ' ', ' '};
  assert(directory.register_instrument(77, ticker, 100, 0));
  assert(engine.apply({context(1), directory_event()}).status() ==
         TransitionStatus::Applied);
  assert(engine
             .apply({context(2),
                     SessionEvent{SessionEventCode::StartOfMarketHours}})
             .status() == TransitionStatus::Applied);
  assert(engine
             .apply({context(3),
                     AddOrderEvent{InstrumentId{0}, OrderId{100}, Side::Buy,
                                   Quantity{50}, price(10'000), std::nullopt}})
             .status() == TransitionStatus::Applied);
  assert(CompleteSnapshotFile::write(path, engine, directory, 100, 1));
}

void write_segment(const std::string &path,
                   const std::vector<NormalizedEvent> &events,
                   std::uint64_t first_sequence) {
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

JournalSegmentCatalogIdentity identity(JournalSegmentCatalog catalog) {
  const auto artifact = JournalSegmentCatalogCodec::artifact_digest(catalog);
  assert(artifact);
  return {std::move(catalog), *artifact};
}

PersistenceManifest manifest_for(const core::RestoredCompleteSnapshot &snapshot,
                                 const JournalSegmentDescriptor &checkpoint,
                                 const JournalSegmentCatalogIdentity &catalog) {
  assert(snapshot.source && checkpoint.last_journal_sequence &&
         checkpoint.source);
  PersistenceManifest manifest;
  manifest.snapshot_journal_sequence = *checkpoint.last_journal_sequence;
  manifest.next_journal_sequence = *checkpoint.last_journal_sequence + 1;
  manifest.journal_committed_bytes = checkpoint.committed_bytes;
  manifest.source = *snapshot.source;
  manifest.snapshot_artifact_digest = snapshot.artifact_digest;
  manifest.journal_prefix_digest = checkpoint.content_digest;
  manifest.segment_catalog =
      SegmentCatalogBinding{catalog.catalog.generation, checkpoint.segment_id,
                            catalog.artifact_digest};
  return manifest;
}

struct Fixture final {
  std::string base;
  std::string snapshot_path;
  std::string catalog_path;
  std::string manifest_path;
  PersistenceManifest full_manifest;
};

void remove_retained(const std::string &path) {
  std::filesystem::remove(path);
  std::filesystem::remove(path + ".tmp");
  for (std::size_t index = 1; index <= 3; ++index)
    std::filesystem::remove(path + ".bak." + std::to_string(index));
}

void cleanup(const Fixture &fixture) {
  remove_retained(fixture.snapshot_path);
  remove_retained(fixture.catalog_path);
  remove_retained(fixture.manifest_path);
  for (std::uint64_t id = 6; id <= 12; ++id)
    std::filesystem::remove(segment_path(fixture.base, id));
  std::filesystem::remove(fixture.base + SegmentedRuntimeHandoff::guard_suffix);
}

Fixture make_fixture(const char *suffix) {
  Fixture fixture;
  fixture.base = unique_base(suffix);
  fixture.snapshot_path = fixture.base + ".snapshot";
  fixture.catalog_path = fixture.base + ".catalog";
  fixture.manifest_path = fixture.base + ".manifest";
  cleanup(fixture);

  write_snapshot(fixture.snapshot_path);
  write_segment(segment_path(fixture.base, 6), extension_events(20), 97);
  write_segment(segment_path(fixture.base, 7), extension_events(30), 99);
  write_segment(segment_path(fixture.base, 8), {}, 101);
  write_segment(segment_path(fixture.base, 9), {}, 101);
  const auto segment6 = descriptor(segment_path(fixture.base, 6), 6,
                                   JournalSegmentState::Sealed, digest(80));
  const auto segment7 =
      descriptor(segment_path(fixture.base, 7), 7, JournalSegmentState::Sealed,
                 segment6.content_digest);
  const auto segment8 =
      descriptor(segment_path(fixture.base, 8), 8, JournalSegmentState::Active,
                 segment7.content_digest);
  const auto full =
      identity(JournalSegmentCatalog{10, {segment6, segment7, segment8}});
  const auto compact =
      identity(JournalSegmentCatalog{11, {segment7, segment8}});
  const auto snapshot =
      CompleteSnapshotFile::restore(fixture.snapshot_path, limits());
  assert(snapshot);
  fixture.full_manifest = manifest_for(*snapshot, segment7, full);
  const auto compact_manifest = manifest_for(*snapshot, segment7, compact);

  assert(core::journal::JournalSegmentCatalogFile::write(fixture.catalog_path,
                                                         full.catalog, 2));
  assert(core::journal::JournalSegmentCatalogFile::write(fixture.catalog_path,
                                                         compact.catalog, 2));
  assert(core::PersistenceManifestFile::write(fixture.manifest_path,
                                              fixture.full_manifest, 2));
  assert(core::PersistenceManifestFile::write(fixture.manifest_path,
                                              compact_manifest, 2));
  return fixture;
}

void add_reclaimable_segments(const Fixture &fixture, std::uint64_t first,
                              std::uint64_t last) {
  for (std::uint64_t id = first; id <= last; ++id)
    write_segment(segment_path(fixture.base, id), {}, 101);
}

core::SegmentedRuntimeHandoffResult restore(const Fixture &fixture) {
  const std::vector<std::string> manifests{fixture.manifest_path};
  const std::vector<std::string> snapshots{fixture.snapshot_path};
  const std::vector<std::string> catalogs{fixture.catalog_path};
  return SegmentedRuntimeHandoff::restore(manifests, snapshots, catalogs,
                                          fixture.base, limits(), {},
                                          JournalSyncMode::None);
}

const core::SegmentedReclamationRecord &
record(const SegmentedReclamationPlanResult &plan, std::uint64_t id) {
  const auto found = std::find_if(
      plan.segments.begin(), plan.segments.end(),
      [id](const auto &candidate) { return candidate.segment_id == id; });
  assert(found != plan.segments.end());
  return *found;
}

void test_plan_is_conservative_idempotent_and_read_only() {
  const auto fixture = make_fixture("classification");
  {
    auto handoff = restore(fixture);
    assert(handoff);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    const auto first = SegmentedReclamationPlanner::plan(
        committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
    const auto second = SegmentedReclamationPlanner::plan(
        committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
    assert(first && first == second);
    assert(first.observed_manifest_count == 2 &&
           first.observed_catalog_count == 2 && first.segments.size() == 4);
    assert(first.selected_segment_count == 2 &&
           first.retained_segment_count == 1 &&
           first.conservative_segment_count == 0 &&
           first.reclaimable_segment_count == 1);
    assert(record(first, 6).disposition ==
           SegmentedReclamationDisposition::RetainedAuthority);
    assert(record(first, 6).catalog_reference_count == 1);
    assert(record(first, 7).disposition ==
               SegmentedReclamationDisposition::SelectedAuthority &&
           record(first, 7).catalog_reference_count == 2);
    assert(record(first, 8).disposition ==
               SegmentedReclamationDisposition::SelectedAuthority &&
           record(first, 8).catalog_reference_count == 2);
    assert(record(first, 9).disposition ==
               SegmentedReclamationDisposition::Reclaimable &&
           record(first, 9).catalog_reference_count == 0);

    std::filesystem::remove(fixture.manifest_path + ".bak.1");
    const auto conservative = SegmentedReclamationPlanner::plan(
        committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
    assert(conservative && conservative.conservative_segment_count == 1 &&
           conservative.reclaimable_segment_count == 1);
    assert(record(conservative, 6).disposition ==
           SegmentedReclamationDisposition::ConservativeCatalog);

    std::filesystem::remove(fixture.catalog_path + ".bak.1");
    const auto reclaimable = SegmentedReclamationPlanner::plan(
        committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
    assert(reclaimable && reclaimable.selected_segment_count == 2 &&
           reclaimable.reclaimable_segment_count == 2);
    assert(record(reclaimable, 6).disposition ==
           SegmentedReclamationDisposition::Reclaimable);
    assert(std::filesystem::exists(segment_path(fixture.base, 6)) &&
           std::filesystem::exists(segment_path(fixture.base, 9)) &&
           committer.ready());
  }
  cleanup(fixture);
}

void test_plan_rejects_ambiguous_authority_artifacts() {
  const auto fixture = make_fixture("authority_ambiguity");
  {
    auto handoff = restore(fixture);
    assert(handoff);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    const auto malformed_path = fixture.catalog_path + ".bak.2";
    {
      std::ofstream output(malformed_path, std::ios::binary | std::ios::trunc);
      output << "not a catalog";
    }
    const auto malformed = SegmentedReclamationPlanner::plan(
        committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
    assert(!malformed && malformed.segments.empty() &&
           malformed.status ==
               SegmentedReclamationPlanStatus::AmbiguousAuthorityArtifact);
    std::filesystem::remove(malformed_path);

    auto unmatched_manifest = fixture.full_manifest;
    assert(unmatched_manifest.segment_catalog);
    ++unmatched_manifest.segment_catalog->generation;
    const auto unmatched_path = fixture.manifest_path + ".bak.2";
    assert(core::PersistenceManifestFile::write(unmatched_path,
                                                unmatched_manifest, 1));
    const auto unmatched = SegmentedReclamationPlanner::plan(
        committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
    assert(!unmatched && unmatched.segments.empty() &&
           unmatched.status ==
               SegmentedReclamationPlanStatus::AmbiguousAuthorityArtifact);
  }
  cleanup(fixture);
}

void test_plan_rejects_missing_and_unsafe_segment_artifacts() {
  {
    const auto fixture = make_fixture("missing");
    std::filesystem::remove(segment_path(fixture.base, 6));
    {
      auto handoff = restore(fixture);
      assert(handoff);
      SegmentedJournalEventCommitter committer(std::move(handoff));
      const auto missing = SegmentedReclamationPlanner::plan(
          committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
      assert(!missing && missing.segments.empty() &&
             missing.status ==
                 SegmentedReclamationPlanStatus::ReferencedSegmentMissing);
      const auto wrong_primary = SegmentedReclamationPlanner::plan(
          committer, fixture.catalog_path + ".bak.1", fixture.manifest_path,
          fixture.base);
      assert(!wrong_primary &&
             wrong_primary.status ==
                 SegmentedReclamationPlanStatus::ConfigurationInvalid);
    }
    cleanup(fixture);
  }
  {
    const auto fixture = make_fixture("unsafe");
    const auto unsafe_path = segment_path(fixture.base, 9);
    std::filesystem::remove(unsafe_path);
    assert(std::filesystem::create_directory(unsafe_path));
    {
      auto handoff = restore(fixture);
      assert(handoff);
      SegmentedJournalEventCommitter committer(std::move(handoff));
      const auto unsafe = SegmentedReclamationPlanner::plan(
          committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
      assert(!unsafe && unsafe.segments.empty() &&
             unsafe.status ==
                 SegmentedReclamationPlanStatus::UnsafeSegmentArtifact);
    }
    cleanup(fixture);
  }
}

#ifndef _WIN32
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

class ExitAtBoundary final : public core::IPersistenceBoundaryObserver {
public:
  explicit ExitAtBoundary(PersistenceBoundary target) : target_(target) {}

  void reached(PersistenceBoundary boundary) noexcept override {
    if (boundary == target_)
      ::_exit(exit_code);
  }

  static constexpr int exit_code = 78;

private:
  PersistenceBoundary target_;
};

class FailNthOperation final : public core::IPersistenceBoundaryObserver {
public:
  FailNthOperation(PersistenceOperation target, std::uint64_t occurrence)
      : target_(target), occurrence_(occurrence) {}

  void reached(PersistenceBoundary) noexcept override {}

  bool fail(PersistenceOperation operation) noexcept override {
    if (operation != target_)
      return false;
    ++observed_;
    return observed_ == occurrence_;
  }

private:
  PersistenceOperation target_;
  std::uint64_t occurrence_;
  std::uint64_t observed_ = 0;
};

class SuspendAtBoundary final : public core::IPersistenceBoundaryObserver {
public:
  explicit SuspendAtBoundary(PersistenceBoundary target) : target_(target) {}

  void reached(PersistenceBoundary boundary) noexcept override {
    if (boundary == target_)
      (void)::kill(::getpid(), SIGSTOP);
  }

private:
  PersistenceBoundary target_;
};

int run_qualifier(const char *mode, const Fixture &fixture,
                  const std::string &record_path,
                  const char *boundary = nullptr) {
  const pid_t child = ::fork();
  assert(child >= 0);
  if (child == 0) {
    if (boundary != nullptr) {
      ::execl(LOB_STORAGE_QUALIFY_PATH, LOB_STORAGE_QUALIFY_PATH, mode,
              record_path.c_str(), boundary, fixture.snapshot_path.c_str(),
              fixture.catalog_path.c_str(), fixture.manifest_path.c_str(),
              fixture.base.c_str(), static_cast<char *>(nullptr));
    } else {
      ::execl(LOB_STORAGE_QUALIFY_PATH, LOB_STORAGE_QUALIFY_PATH, mode,
              record_path.c_str(), fixture.snapshot_path.c_str(),
              fixture.catalog_path.c_str(), fixture.manifest_path.c_str(),
              fixture.base.c_str(), static_cast<char *>(nullptr));
    }
    ::_exit(127);
  }
  int status = 0;
  assert(::waitpid(child, &status, 0) == child && WIFEXITED(status));
  return WEXITSTATUS(status);
}

void verify_primary_authority(const Fixture &fixture) {
  const auto restarted = restore(fixture);
  assert(restarted && restarted.ownership->active_segment_id() == 8);
  assert(restarted.authority.selected_manifest_path == fixture.manifest_path);
  assert(restarted.authority.selected_catalog_path == fixture.catalog_path);
  assert(restarted.authority.restart.state->last_journal_sequence == 100);
  assert(restarted.authority.restart.state->source == source());
  assert(restarted.authority.restart.state->engine->get_order_shares(100) ==
         50);
}

void test_executor_removes_one_candidate_and_proves_restart() {
  const auto fixture = make_fixture("execute_success");
  {
    auto handoff = restore(fixture);
    assert(handoff);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    const auto executed = SegmentedReclamationExecutor::execute_one(
        committer, fixture.snapshot_path, fixture.catalog_path,
        fixture.manifest_path, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(executed &&
           executed.status == SegmentedReclamationExecutionStatus::Removed);
    assert(executed.candidate && executed.candidate->segment_id == 9 &&
           executed.removed && executed.pre_delete_restart_verified &&
           executed.post_delete_restart_verified);
    assert(!std::filesystem::exists(segment_path(fixture.base, 9)));
    for (std::uint64_t id = 6; id <= 8; ++id)
      assert(std::filesystem::exists(segment_path(fixture.base, id)));
    assert(committer.ready());

    const auto nothing = SegmentedReclamationExecutor::execute_one(
        committer, fixture.snapshot_path, fixture.catalog_path,
        fixture.manifest_path, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(nothing &&
           nothing.status ==
               SegmentedReclamationExecutionStatus::NothingToReclaim &&
           !nothing.candidate && !nothing.removed && committer.ready());

    AdapterExtensionEvent extension{};
    extension.type_code = 90;
    const auto committed = committer.engine()->apply_with_commit(
        {context(90), extension}, committer);
    assert(committed.status() == TransitionStatus::Ignored);
    assert(committer.ready() && committer.last_journal_sequence() == 101);
  }
  {
    const auto restarted = restore(fixture);
    assert(restarted && restarted.ownership->active_segment_id() == 8);
    assert(restarted.authority.restart.state->last_journal_sequence == 101);
    assert(restarted.authority.restart.state->engine->get_order_shares(100) ==
           50);
  }
  cleanup(fixture);
}

void test_executor_refuses_a_locked_candidate_without_sticking_committer() {
  const auto fixture = make_fixture("execute_locked");
  {
    auto handoff = restore(fixture);
    assert(handoff);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    JournalFileWriter competing(segment_path(fixture.base, 9), {},
                                JournalSyncMode::None, false);
    assert(competing.is_open());
    const auto refused = SegmentedReclamationExecutor::execute_one(
        committer, fixture.snapshot_path, fixture.catalog_path,
        fixture.manifest_path, fixture.base, limits(), {},
        JournalSyncMode::None);
    assert(!refused &&
           refused.status ==
               SegmentedReclamationExecutionStatus::CandidateLockUnavailable);
    assert(refused.candidate && refused.candidate->segment_id == 9 &&
           !refused.removed && refused.pre_delete_restart_verified &&
           !refused.post_delete_restart_verified);
    assert(std::filesystem::exists(segment_path(fixture.base, 9)) &&
           committer.ready());
  }
  cleanup(fixture);
}

void test_executor_process_crash_campaign() {
  struct Case final {
    PersistenceBoundary boundary;
    bool candidate_exists;
  };
  constexpr std::array cases{
      Case{PersistenceBoundary::ReclamationPreDeleteRestartVerified, true},
      Case{PersistenceBoundary::ReclamationPreDeleteWriterReopened, true},
      Case{PersistenceBoundary::ReclamationCandidateLocked, true},
      Case{PersistenceBoundary::ReclamationCandidateUnlinked, false},
      Case{PersistenceBoundary::ReclamationDirectorySynced, false},
      Case{PersistenceBoundary::ReclamationPostDeleteRestartVerified, false},
      Case{PersistenceBoundary::ReclamationPostDeleteWriterReopened, false},
  };
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto fixture = make_fixture("execute_crash");
    const pid_t child = ::fork();
    assert(child >= 0);
    if (child == 0) {
      auto handoff = restore(fixture);
      assert(handoff);
      SegmentedJournalEventCommitter committer(std::move(handoff));
      ExitAtBoundary observer(cases[index].boundary);
      (void)SegmentedReclamationExecutor::execute_one(
          committer, fixture.snapshot_path, fixture.catalog_path,
          fixture.manifest_path, fixture.base, limits(), {},
          JournalSyncMode::None, &observer);
      ::_exit(90);
    }
    int status = 0;
    assert(::waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status));
    assert(WEXITSTATUS(status) == ExitAtBoundary::exit_code);
    assert(std::filesystem::exists(segment_path(fixture.base, 9)) ==
           cases[index].candidate_exists);
    verify_primary_authority(fixture);
    cleanup(fixture);
  }
}

void test_executor_returned_failure_campaign() {
  struct Case final {
    PersistenceOperation operation;
    SegmentedReclamationExecutionStatus expected_status;
    bool candidate_exists;
    bool committer_ready;
    bool pre_delete_verified;
    bool post_delete_verified;
  };
  constexpr std::array cases{
      Case{PersistenceOperation::ReclamationPreDeleteRestart,
           SegmentedReclamationExecutionStatus::PreDeleteVerificationFailed,
           true, false, false, false},
      Case{PersistenceOperation::ReclamationPreDeleteWriterReopen,
           SegmentedReclamationExecutionStatus::ActiveWriterReopenFailed, true,
           false, true, false},
      Case{PersistenceOperation::ReclamationCandidateUnlink,
           SegmentedReclamationExecutionStatus::CandidateUnlinkFailed, true,
           true, true, false},
      Case{PersistenceOperation::ReclamationDirectorySync,
           SegmentedReclamationExecutionStatus::DirectorySyncFailed, false,
           false, true, true},
      Case{PersistenceOperation::ReclamationDirectoryClose,
           SegmentedReclamationExecutionStatus::DirectorySyncFailed, false,
           false, true, true},
      Case{PersistenceOperation::ReclamationPostDeleteRestart,
           SegmentedReclamationExecutionStatus::PostDeleteVerificationFailed,
           false, false, true, false},
      Case{PersistenceOperation::ReclamationPostDeleteWriterReopen,
           SegmentedReclamationExecutionStatus::ActiveWriterReopenFailed, false,
           false, true, true},
  };
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const auto fixture = make_fixture("execute_returned");
    {
      auto handoff = restore(fixture);
      assert(handoff);
      SegmentedJournalEventCommitter committer(std::move(handoff));
      FailOperation observer(cases[index].operation);
      const auto result = SegmentedReclamationExecutor::execute_one(
          committer, fixture.snapshot_path, fixture.catalog_path,
          fixture.manifest_path, fixture.base, limits(), {},
          JournalSyncMode::None, &observer);
      assert(observer.triggered());
      assert(!result && result.status == cases[index].expected_status);
      assert(result.removed == !cases[index].candidate_exists);
      assert(result.pre_delete_restart_verified ==
             cases[index].pre_delete_verified);
      assert(result.post_delete_restart_verified ==
             cases[index].post_delete_verified);
      assert(committer.ready() == cases[index].committer_ready);
      assert(committer.failed() == !cases[index].committer_ready);
      assert(std::filesystem::exists(segment_path(fixture.base, 9)) ==
             cases[index].candidate_exists);
    }
    verify_primary_authority(fixture);
    cleanup(fixture);
  }
}

void test_bounded_executor_enforces_segment_and_retention_limits() {
  const auto fixture = make_fixture("batch_retention");
  add_reclaimable_segments(fixture, 10, 12);
  {
    auto handoff = restore(fixture);
    assert(handoff);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    const SegmentedReclamationPolicy first_policy{2, 1ULL << 30, 1};
    const auto first = SegmentedReclamationExecutor::execute_bounded(
        committer, fixture.snapshot_path, fixture.catalog_path,
        fixture.manifest_path, fixture.base, limits(), first_policy, {},
        JournalSyncMode::None);
    assert(first && first.status ==
                        SegmentedReclamationBatchStatus::SegmentLimitReached);
    assert(first.removed_segments.size() == 2 &&
           first.removed_segments[0].segment_id == 9 &&
           first.removed_segments[1].segment_id == 10 &&
           first.remaining_reclaimable_segments == 2 && first.next_candidate &&
           first.next_candidate->segment_id == 11 && committer.ready());

    const SegmentedReclamationPolicy finish_policy{4, 1ULL << 30, 1};
    const auto finished = SegmentedReclamationExecutor::execute_bounded(
        committer, fixture.snapshot_path, fixture.catalog_path,
        fixture.manifest_path, fixture.base, limits(), finish_policy, {},
        JournalSyncMode::None);
    assert(finished && finished.status ==
                           SegmentedReclamationBatchStatus::RetentionSatisfied);
    assert(finished.removed_segments.size() == 1 &&
           finished.removed_segments[0].segment_id == 11 &&
           finished.remaining_reclaimable_segments == 1 &&
           !finished.next_candidate && committer.ready());

    const auto idempotent = SegmentedReclamationExecutor::execute_bounded(
        committer, fixture.snapshot_path, fixture.catalog_path,
        fixture.manifest_path, fixture.base, limits(), finish_policy, {},
        JournalSyncMode::None);
    assert(idempotent &&
           idempotent.status ==
               SegmentedReclamationBatchStatus::RetentionSatisfied);
    assert(idempotent.removed_segments.empty() &&
           idempotent.remaining_reclaimable_segments == 1);
    for (std::uint64_t id = 9; id <= 11; ++id)
      assert(!std::filesystem::exists(segment_path(fixture.base, id)));
    assert(std::filesystem::exists(segment_path(fixture.base, 12)));
  }
  verify_primary_authority(fixture);
  cleanup(fixture);
}

void test_bounded_executor_enforces_byte_and_policy_limits() {
  const auto fixture = make_fixture("batch_limits");
  write_segment(segment_path(fixture.base, 9), extension_events(40), 101);
  write_segment(segment_path(fixture.base, 10), extension_events(40), 101);
  {
    auto handoff = restore(fixture);
    assert(handoff);
    SegmentedJournalEventCommitter committer(std::move(handoff));
    const auto plan = SegmentedReclamationPlanner::plan(
        committer, fixture.catalog_path, fixture.manifest_path, fixture.base);
    assert(plan);
    const auto bytes = record(plan, 9).observed_bytes;
    assert(bytes > 1 && record(plan, 10).observed_bytes == bytes);

    const SegmentedReclamationPolicy byte_policy{4, bytes, 0};
    const auto limited = SegmentedReclamationExecutor::execute_bounded(
        committer, fixture.snapshot_path, fixture.catalog_path,
        fixture.manifest_path, fixture.base, limits(), byte_policy, {},
        JournalSyncMode::None);
    assert(limited &&
           limited.status == SegmentedReclamationBatchStatus::ByteLimitReached);
    assert(limited.removed_segments.size() == 1 &&
           limited.removed_segments[0].segment_id == 9 &&
           limited.removed_bytes == bytes && limited.next_candidate &&
           limited.next_candidate->segment_id == 10 && committer.ready());

    constexpr std::array invalid_policies{
        SegmentedReclamationPolicy{0, 1, 0},
        SegmentedReclamationPolicy{1, 0, 0},
        SegmentedReclamationPolicy{
            SegmentedReclamationPlanner::maximum_observed_segments + 1, 1, 0},
    };
    for (const auto &policy : invalid_policies) {
      const auto invalid = SegmentedReclamationExecutor::execute_bounded(
          committer, fixture.snapshot_path, fixture.catalog_path,
          fixture.manifest_path, fixture.base, limits(), policy, {},
          JournalSyncMode::None);
      assert(!invalid &&
             invalid.status == SegmentedReclamationBatchStatus::PolicyInvalid);
      assert(invalid.removed_segments.empty() && committer.ready());
    }
    assert(std::filesystem::exists(segment_path(fixture.base, 10)));
  }
  verify_primary_authority(fixture);
  cleanup(fixture);
}

void test_bounded_executor_stops_and_reports_partial_failures() {
  {
    const auto fixture = make_fixture("batch_retryable_failure");
    add_reclaimable_segments(fixture, 10, 11);
    {
      auto handoff = restore(fixture);
      assert(handoff);
      SegmentedJournalEventCommitter committer(std::move(handoff));
      FailNthOperation observer(
          PersistenceOperation::ReclamationCandidateUnlink, 2);
      const SegmentedReclamationPolicy policy{4, 1ULL << 30, 0};
      const auto failed = SegmentedReclamationExecutor::execute_bounded(
          committer, fixture.snapshot_path, fixture.catalog_path,
          fixture.manifest_path, fixture.base, limits(), policy, {},
          JournalSyncMode::None, &observer);
      assert(!failed &&
             failed.status == SegmentedReclamationBatchStatus::ExecutionFailed);
      assert(failed.removed_segments.size() == 1 &&
             failed.removed_segments[0].segment_id == 9 &&
             failed.remaining_reclaimable_segments == 2 &&
             failed.next_candidate && failed.next_candidate->segment_id == 10);
      assert(failed.last_execution &&
             failed.last_execution->status ==
                 SegmentedReclamationExecutionStatus::CandidateUnlinkFailed);
      assert(committer.ready() &&
             !std::filesystem::exists(segment_path(fixture.base, 9)) &&
             std::filesystem::exists(segment_path(fixture.base, 10)) &&
             std::filesystem::exists(segment_path(fixture.base, 11)));
    }
    verify_primary_authority(fixture);
    cleanup(fixture);
  }
  {
    const auto fixture = make_fixture("batch_sticky_failure");
    add_reclaimable_segments(fixture, 10, 10);
    {
      auto handoff = restore(fixture);
      assert(handoff);
      SegmentedJournalEventCommitter committer(std::move(handoff));
      FailNthOperation observer(PersistenceOperation::ReclamationDirectorySync,
                                2);
      const SegmentedReclamationPolicy policy{4, 1ULL << 30, 0};
      const auto failed = SegmentedReclamationExecutor::execute_bounded(
          committer, fixture.snapshot_path, fixture.catalog_path,
          fixture.manifest_path, fixture.base, limits(), policy, {},
          JournalSyncMode::None, &observer);
      assert(!failed && failed.removed_segments.size() == 2 &&
             failed.remaining_reclaimable_segments == 0 &&
             !failed.next_candidate && failed.last_execution &&
             failed.last_execution->status ==
                 SegmentedReclamationExecutionStatus::DirectorySyncFailed);
      assert(committer.failed() &&
             !std::filesystem::exists(segment_path(fixture.base, 9)) &&
             !std::filesystem::exists(segment_path(fixture.base, 10)));
    }
    verify_primary_authority(fixture);
    cleanup(fixture);
  }
}

void test_power_loss_record_is_durable_bound_and_boot_scoped() {
  const auto fixture = make_fixture("power_record");
  const auto record_path = fixture.base + ".power-loss-record";
  std::filesystem::remove(record_path);
  assert(run_qualifier("prepare", fixture, record_path, "after-unlink") == 0);
  assert(std::filesystem::file_size(record_path) == 168);
  assert(run_qualifier("prepare", fixture, record_path, "after-unlink") == 1);
  assert(run_qualifier("verify", fixture, record_path) == 2);
  {
    std::fstream record_file(record_path,
                             std::ios::binary | std::ios::in | std::ios::out);
    assert(record_file);
    record_file.seekp(-1, std::ios::end);
    const char corrupted = '\x7f';
    record_file.write(&corrupted, 1);
    assert(record_file);
  }
  assert(run_qualifier("verify", fixture, record_path) == 1);
  std::filesystem::remove(record_path);
  cleanup(fixture);
}

void test_power_loss_pause_boundaries_are_test_fixture_only() {
  constexpr std::array boundaries{
      PersistenceBoundary::ReclamationCandidateUnlinked,
      PersistenceBoundary::ReclamationDirectorySynced,
  };
  for (const auto boundary : boundaries) {
    const auto fixture = make_fixture("power_pause");
    const pid_t child = ::fork();
    assert(child >= 0);
    if (child == 0) {
      auto handoff = restore(fixture);
      assert(handoff);
      SegmentedJournalEventCommitter committer(std::move(handoff));
      SuspendAtBoundary observer(boundary);
      (void)SegmentedReclamationExecutor::execute_one(
          committer, fixture.snapshot_path, fixture.catalog_path,
          fixture.manifest_path, fixture.base, limits(), {},
          JournalSyncMode::None, &observer);
      ::_exit(90);
    }
    int status = 0;
    assert(::waitpid(child, &status, WUNTRACED) == child);
    assert(WIFSTOPPED(status) && WSTOPSIG(status) == SIGSTOP);
    assert(!std::filesystem::exists(segment_path(fixture.base, 9)));
    assert(::kill(child, SIGKILL) == 0);
    assert(::waitpid(child, &status, 0) == child && WIFSIGNALED(status));
    verify_primary_authority(fixture);
    cleanup(fixture);
  }
}
#endif

} // namespace

int main() {
  test_plan_is_conservative_idempotent_and_read_only();
  test_plan_rejects_ambiguous_authority_artifacts();
  test_plan_rejects_missing_and_unsafe_segment_artifacts();
#ifndef _WIN32
  test_executor_removes_one_candidate_and_proves_restart();
  test_executor_refuses_a_locked_candidate_without_sticking_committer();
  test_executor_process_crash_campaign();
  test_executor_returned_failure_campaign();
  test_bounded_executor_enforces_segment_and_retention_limits();
  test_bounded_executor_enforces_byte_and_policy_limits();
  test_bounded_executor_stops_and_reports_partial_failures();
  test_power_loss_record_is_durable_bound_and_boot_scoped();
  test_power_loss_pause_boundaries_are_test_fixture_only();
#endif
  return 0;
}
