#include "core/PortableRuntimePersistence.h"

#include <array>
#include <filesystem>
#include <limits>
#include <utility>
#include <vector>

#include "core/PersistenceManifest.h"

namespace core {
namespace {

bool exists(const std::string &path) noexcept {
  std::error_code error;
  return std::filesystem::exists(path, error);
}

PortableStartupResult
failure(PortableStartupStatus status,
        RestartStatus restart_status = RestartStatus::ConfigurationInvalid,
        JournalCommitterStatus committer_status =
            JournalCommitterStatus::WriterUnavailable) {
  PortableStartupResult result;
  result.status = status;
  result.restart_status = restart_status;
  result.committer_status = committer_status;
  return result;
}

} // namespace

PortableRuntimeState::PortableRuntimeState(
    std::unique_ptr<LobEngine> engine,
    std::unique_ptr<protocol::StockDirectory> directory,
    std::unique_ptr<JournalEventCommitter> committer,
    std::optional<std::uint64_t> baseline_journal_sequence,
    std::string snapshot_path, std::string journal_path,
    std::string manifest_path, bool restored_from_backup,
    bool recovered_incomplete_tail)
    : engine_(std::move(engine)), directory_(std::move(directory)),
      committer_(std::move(committer)),
      baseline_journal_sequence_(baseline_journal_sequence),
      snapshot_path_(std::move(snapshot_path)),
      journal_path_(std::move(journal_path)),
      manifest_path_(std::move(manifest_path)),
      restored_from_backup_(restored_from_backup),
      recovered_incomplete_tail_(recovered_incomplete_tail) {}

std::optional<std::uint64_t>
PortableRuntimeState::current_journal_sequence() const noexcept {
  const auto committed = committer_->last_journal_sequence();
  return committed ? committed : baseline_journal_sequence_;
}

bool PortableRuntimeState::checkpoint(std::size_t retention_count) const {
  return checkpoint(*engine_, *directory_, retention_count);
}

bool PortableRuntimeState::checkpoint(const LobEngine &engine,
                                      const protocol::StockDirectory &directory,
                                      std::size_t retention_count) const {
  const auto sequence = current_journal_sequence();
  if (!sequence || *sequence == std::numeric_limits<std::uint64_t>::max()) {
    return false;
  }
  const auto journal = journal::JournalFileScanner::scan(journal_path_);
  if (journal.status != journal::JournalScanStatus::Complete ||
      journal.last_journal_sequence != sequence || !journal.source) {
    return false;
  }
  CompleteSnapshotIdentity snapshot;
  if (!CompleteSnapshotFile::write(snapshot_path_, engine, directory, *sequence,
                                   retention_count, nullptr, &snapshot) ||
      snapshot.source != journal.source) {
    return false;
  }
  const PersistenceManifest manifest{
      *sequence,
      *sequence + 1,
      journal.committed_bytes,
      *journal.source,
      snapshot.artifact_digest,
      journal.committed_digest,
      std::nullopt,
  };
  return PersistenceManifestFile::write(manifest_path_, manifest,
                                        retention_count);
}

PortableStartupResult
PortableRuntimePersistence::start(const PortablePersistenceConfig &config) {
  if (config.snapshot_path.empty() || config.journal_path.empty() ||
      config.order_capacity == 0 ||
      config.state_limits.active_order_capacity == 0) {
    return failure(PortableStartupStatus::ConfigurationInvalid);
  }

  const bool journal_exists = exists(config.journal_path);
  const bool primary_snapshot_exists = exists(config.snapshot_path);
  const std::string backup_path = config.snapshot_path + ".bak.1";
  const bool backup_snapshot_exists = exists(backup_path);
  const std::string manifest_path = config.snapshot_path + ".manifest";
  const std::string backup_manifest_path = manifest_path + ".bak.1";
  const bool primary_manifest_exists = exists(manifest_path);
  const bool backup_manifest_exists = exists(backup_manifest_path);
  if (!config.resume_state &&
      (journal_exists || primary_snapshot_exists || backup_snapshot_exists ||
       primary_manifest_exists || backup_manifest_exists)) {
    return failure(PortableStartupStatus::ExistingArtifactsRefused);
  }
  if (config.resume_state && !journal_exists &&
      (primary_snapshot_exists || backup_snapshot_exists ||
       primary_manifest_exists || backup_manifest_exists)) {
    return failure(PortableStartupStatus::IncompleteArtifactSet);
  }
  if (config.resume_state &&
      (primary_manifest_exists || backup_manifest_exists) &&
      !primary_snapshot_exists && !backup_snapshot_exists) {
    return failure(PortableStartupStatus::IncompleteArtifactSet);
  }

  std::unique_ptr<LobEngine> engine;
  std::unique_ptr<protocol::StockDirectory> directory;
  std::optional<std::uint64_t> baseline_sequence;
  PortableStartupStatus ready_status = PortableStartupStatus::ReadyFresh;
  bool restored_from_backup = false;
  bool recovered_incomplete_tail = false;
  RestartStatus restart_status = RestartStatus::Restored;

  if (config.resume_state && journal_exists) {
    if (config.repair_incomplete_tail) {
      const auto initial_scan = journal::JournalFileScanner::scan(
          config.journal_path, config.journal_limits);
      if (initial_scan.status == journal::JournalScanStatus::IncompleteTail) {
        journal::JournalFileWriter repairer(
            config.journal_path, config.journal_limits, config.sync_mode, true);
        if (!repairer.is_open() || !repairer.recovered_incomplete_tail()) {
          return failure(PortableStartupStatus::CommitterUnavailable,
                         RestartStatus::JournalInvalid,
                         JournalCommitterStatus::WriterUnavailable);
        }
        recovered_incomplete_tail = true;
      }
    }
    TransactionalRestartResult restored;
    if (primary_manifest_exists || backup_manifest_exists) {
      std::vector<PersistenceManifest> manifests;
      for (const auto &path : {manifest_path, backup_manifest_path}) {
        if (!exists(path)) continue;
        const auto manifest = PersistenceManifestFile::restore(path);
        if (manifest) manifests.push_back(*manifest);
      }
      if (manifests.empty()) {
        return failure(PortableStartupStatus::ManifestInvalid,
                       RestartStatus::ManifestMismatch);
      }
      const std::array<std::pair<std::string, bool>, 2> snapshots{{
          {config.snapshot_path, false}, {backup_path, true}}};
      for (const auto &manifest : manifests) {
        for (const auto &[path, backup] : snapshots) {
          if (!exists(path)) continue;
          restored = TransactionalRestart::restore(
              path, config.journal_path, config.state_limits,
              config.journal_limits, &manifest);
          if (restored) {
            restored_from_backup = backup;
            break;
          }
        }
        if (restored) break;
      }
      ready_status = PortableStartupStatus::ReadyFromSnapshotAndJournal;
    } else {
      // A pre-manifest snapshot or a snapshot published before the first
      // manifest is never trusted. A complete journal from sequence zero is
      // the safe migration and crash-recovery path.
      if (primary_snapshot_exists || backup_snapshot_exists) {
        const auto migration_scan = journal::JournalFileScanner::scan(
            config.journal_path, config.journal_limits);
        if (migration_scan.status != journal::JournalScanStatus::Complete ||
            migration_scan.first_journal_sequence != 0) {
          return failure(PortableStartupStatus::RestartFailed,
                         RestartStatus::CutoverMismatch);
        }
      }
      restored = TransactionalRestart::restore_journal(
          config.journal_path, config.state_limits, 0, config.journal_limits);
      ready_status = PortableStartupStatus::ReadyFromJournal;
    }
    if (!restored) {
      return failure(PortableStartupStatus::RestartFailed, restored.status);
    }
    restart_status = restored.status;
    engine = std::move(restored.state->engine);
    directory = std::move(restored.state->directory);
    if (restored.journal_scan.last_journal_sequence) {
      baseline_sequence = restored.journal_scan.last_journal_sequence;
    } else if (ready_status ==
               PortableStartupStatus::ReadyFromSnapshotAndJournal) {
      baseline_sequence = restored.state->last_journal_sequence;
    }
  } else {
    engine = std::make_unique<LobEngine>(
        config.order_capacity, config.state_limits.active_order_capacity,
        nullptr, config.state_limits.participant_position_capacity,
        config.state_limits.match_capacity);
    directory = std::make_unique<protocol::StockDirectory>();
  }

  std::uint64_t next_sequence = 0;
  if (baseline_sequence) {
    if (*baseline_sequence == std::numeric_limits<std::uint64_t>::max()) {
      return failure(PortableStartupStatus::SequenceExhausted, restart_status,
                     JournalCommitterStatus::SequenceExhausted);
    }
    next_sequence = *baseline_sequence + 1;
  }
  auto committer = std::make_unique<JournalEventCommitter>(
      config.journal_path, next_sequence, config.journal_limits,
      config.sync_mode, config.repair_incomplete_tail);
  if (!committer->ready()) {
    return failure(PortableStartupStatus::CommitterUnavailable, restart_status,
                   committer->status());
  }

  PortableStartupResult result;
  result.status = ready_status;
  result.restart_status = restart_status;
  result.committer_status = committer->status();
  result.state = std::make_unique<PortableRuntimeState>(
      std::move(engine), std::move(directory), std::move(committer),
      baseline_sequence, config.snapshot_path, config.journal_path,
      manifest_path, restored_from_backup, recovered_incomplete_tail);
  return result;
}

} // namespace core
