#include "core/SegmentedArtifactCleanup.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <limits>
#include <optional>
#include <unordered_set>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "core/SegmentedEventCommitter.h"

namespace core {
namespace {

std::optional<std::string> normalized_path(const std::string &path) noexcept {
  try {
    if (path.empty() || path.find('\0') != std::string::npos ||
        path.size() >= journal::JournalSegmentLayout::maximum_path_bytes)
      return std::nullopt;
    std::error_code error;
    auto absolute = std::filesystem::absolute(path, error);
    if (error)
      return std::nullopt;
    return absolute.lexically_normal().string();
  } catch (...) {
    return std::nullopt;
  }
}

bool synchronize_parent(const std::string &path) noexcept {
#ifndef _WIN32
  try {
    const auto parent = std::filesystem::path(path).parent_path();
    const std::string directory = parent.empty() ? "." : parent.string();
    int flags = O_RDONLY | O_CLOEXEC;
#ifdef O_DIRECTORY
    flags |= O_DIRECTORY;
#endif
    const int fd = ::open(directory.c_str(), flags);
    if (fd < 0)
      return false;
    const bool synced = ::fsync(fd) == 0;
    const bool closed = ::close(fd) == 0;
    return synced && closed;
  } catch (...) {
    return false;
  }
#else
  (void)path;
  return true;
#endif
}

SegmentedCleanupDisposition
remove_candidate(const std::string &path, bool require_empty,
                 std::uint64_t &observed_bytes) noexcept {
#ifndef _WIN32
  struct stat observed{};
  if (::lstat(path.c_str(), &observed) != 0) {
    return errno == ENOENT ? SegmentedCleanupDisposition::Absent
                           : SegmentedCleanupDisposition::IoFailure;
  }
  if (!S_ISREG(observed.st_mode))
    return SegmentedCleanupDisposition::UnsafeTypeRefused;
  if (observed.st_size < 0)
    return SegmentedCleanupDisposition::IoFailure;
  observed_bytes = static_cast<std::uint64_t>(observed.st_size);

  int flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
  flags |= O_NOFOLLOW;
#endif
  const int fd = ::open(path.c_str(), flags);
  if (fd < 0) {
    return errno == ELOOP ? SegmentedCleanupDisposition::UnsafeTypeRefused
                          : SegmentedCleanupDisposition::IoFailure;
  }

  struct stat opened{};
  if (::fstat(fd, &opened) != 0 || !S_ISREG(opened.st_mode) ||
      opened.st_dev != observed.st_dev || opened.st_ino != observed.st_ino) {
    (void)::close(fd);
    return SegmentedCleanupDisposition::UnsafeTypeRefused;
  }
  if (opened.st_size < 0) {
    (void)::close(fd);
    return SegmentedCleanupDisposition::IoFailure;
  }
  observed_bytes = static_cast<std::uint64_t>(opened.st_size);
  if (require_empty && opened.st_size != 0) {
    (void)::close(fd);
    return SegmentedCleanupDisposition::NonEmptyRefused;
  }
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    const int lock_error = errno;
    (void)::close(fd);
    return lock_error == EWOULDBLOCK || lock_error == EAGAIN
               ? SegmentedCleanupDisposition::OwnershipUnavailable
               : SegmentedCleanupDisposition::IoFailure;
  }

  struct stat locked{};
  if (::fstat(fd, &locked) != 0 || !S_ISREG(locked.st_mode) ||
      locked.st_dev != opened.st_dev || locked.st_ino != opened.st_ino ||
      locked.st_size < 0) {
    (void)::flock(fd, LOCK_UN);
    (void)::close(fd);
    return SegmentedCleanupDisposition::UnsafeTypeRefused;
  }
  observed_bytes = static_cast<std::uint64_t>(locked.st_size);
  if (require_empty && locked.st_size != 0) {
    (void)::flock(fd, LOCK_UN);
    (void)::close(fd);
    return SegmentedCleanupDisposition::NonEmptyRefused;
  }

  struct stat current{};
  if (::lstat(path.c_str(), &current) != 0 || !S_ISREG(current.st_mode) ||
      current.st_dev != opened.st_dev || current.st_ino != opened.st_ino) {
    (void)::flock(fd, LOCK_UN);
    (void)::close(fd);
    return SegmentedCleanupDisposition::UnsafeTypeRefused;
  }
  if (::unlink(path.c_str()) != 0) {
    (void)::flock(fd, LOCK_UN);
    (void)::close(fd);
    return SegmentedCleanupDisposition::IoFailure;
  }

  const bool parent_synced = synchronize_parent(path);
  (void)::flock(fd, LOCK_UN);
  const bool closed = ::close(fd) == 0;
  return parent_synced && closed
             ? SegmentedCleanupDisposition::Removed
             : SegmentedCleanupDisposition::RemovedDirectorySyncFailed;
#else
  try {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory)
      return SegmentedCleanupDisposition::Absent;
    if (error)
      return SegmentedCleanupDisposition::IoFailure;
    if (!std::filesystem::is_regular_file(status))
      return SegmentedCleanupDisposition::UnsafeTypeRefused;
    observed_bytes = std::filesystem::file_size(path, error);
    if (error)
      return SegmentedCleanupDisposition::IoFailure;
    if (require_empty && observed_bytes != 0)
      return SegmentedCleanupDisposition::NonEmptyRefused;
    if (!std::filesystem::remove(path, error) || error)
      return SegmentedCleanupDisposition::IoFailure;
    return SegmentedCleanupDisposition::Removed;
  } catch (...) {
    return SegmentedCleanupDisposition::IoFailure;
  }
#endif
}

bool safe_disposition(SegmentedCleanupDisposition disposition) noexcept {
  return disposition == SegmentedCleanupDisposition::Absent ||
         disposition == SegmentedCleanupDisposition::Removed;
}

std::string backup_path(const std::string &primary, std::size_t index) {
  return primary + ".bak." + std::to_string(index);
}

bool same_normalized_path(const std::string &left,
                          const std::string &right) noexcept {
  const auto normalized_left = normalized_path(left);
  const auto normalized_right = normalized_path(right);
  return normalized_left && normalized_right &&
         *normalized_left == *normalized_right;
}

std::optional<std::uint64_t>
regular_file_size(const std::string &path) noexcept {
#ifndef _WIN32
  struct stat state{};
  if (::lstat(path.c_str(), &state) != 0 || !S_ISREG(state.st_mode) ||
      state.st_size < 0)
    return std::nullopt;
  return static_cast<std::uint64_t>(state.st_size);
#else
  try {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || !std::filesystem::is_regular_file(status))
      return std::nullopt;
    const auto size = std::filesystem::file_size(path, error);
    return error ? std::nullopt : std::optional<std::uint64_t>{size};
  } catch (...) {
    return std::nullopt;
  }
#endif
}

struct SnapshotObservation final {
  std::size_t index = 0;
  std::string path;
  std::optional<CompleteSnapshotIdentity> identity;
  std::uint64_t bytes = 0;
};

struct CatalogObservation final {
  std::size_t index = 0;
  std::string path;
  std::optional<journal::JournalSegmentCatalogIdentity> identity;
  std::uint64_t bytes = 0;
};

bool snapshot_matches(const PersistenceManifest &manifest,
                      const CompleteSnapshotIdentity &identity) noexcept {
  return identity.journal_sequence == manifest.snapshot_journal_sequence &&
         identity.source && *identity.source == manifest.source &&
         identity.artifact_digest == manifest.snapshot_artifact_digest;
}

bool catalog_matches(
    const PersistenceManifest &manifest,
    const journal::JournalSegmentCatalogIdentity &identity) noexcept {
  return manifest.segment_catalog &&
         manifest_authorizes_segment_catalog(manifest, identity);
}

} // namespace

SegmentedCleanupResult SegmentedArtifactCleanup::cleanup(
    SegmentedJournalEventCommitter &committer,
    const std::string &snapshot_primary_path,
    const std::string &catalog_primary_path,
    const std::string &manifest_primary_path,
    const std::string &journal_base_path) noexcept {
  SegmentedCleanupResult result;
  try {
    auto *owner = committer.handoff_.ownership.get();
    const auto *selected =
        committer.handoff_.authority.selected_catalog_identity
            ? &*committer.handoff_.authority.selected_catalog_identity
            : nullptr;
    if (!committer.ready() || owner == nullptr || owner->guard_fd_ < 0 ||
        !owner->writer_ || !owner->writer_->is_open() || selected == nullptr ||
        selected->catalog.segments.empty()) {
      result.status = SegmentedCleanupStatus::CommitterUnavailable;
      return result;
    }

    const auto &active = selected->catalog.segments.back();
    const auto expected_active = journal::JournalSegmentLayout::path(
        journal_base_path, active.segment_id);
    if (!expected_active ||
        active.state != journal::JournalSegmentState::Active ||
        active.segment_id != owner->active_segment_id_ ||
        *expected_active != owner->active_segment_path_ ||
        active.segment_id == std::numeric_limits<std::uint64_t>::max()) {
      result.status = SegmentedCleanupStatus::ConfigurationInvalid;
      return result;
    }
    const auto successor = journal::JournalSegmentLayout::path(
        journal_base_path, active.segment_id + 1);
    if (!successor) {
      result.status = SegmentedCleanupStatus::ConfigurationInvalid;
      return result;
    }

    result.artifacts = {{
        {SegmentedCleanupArtifactKind::SnapshotTemporary,
         snapshot_primary_path + ".tmp"},
        {SegmentedCleanupArtifactKind::CatalogTemporary,
         catalog_primary_path + ".tmp"},
        {SegmentedCleanupArtifactKind::ManifestTemporary,
         manifest_primary_path + ".tmp"},
        {SegmentedCleanupArtifactKind::OrphanSuccessor, *successor},
    }};

    std::unordered_set<std::string> topology_paths;
    std::unordered_set<std::string> protected_paths;
    std::unordered_set<std::string> candidate_paths;
    const auto insert_normalized = [](std::unordered_set<std::string> &paths,
                                      const std::string &path) {
      const auto normalized = normalized_path(path);
      return normalized && paths.insert(*normalized).second;
    };
    if (!insert_normalized(topology_paths, owner->guard_path_)) {
      result.status = SegmentedCleanupStatus::ConfigurationInvalid;
      return result;
    }
    for (const auto &segment : selected->catalog.segments) {
      const auto path = journal::JournalSegmentLayout::path(journal_base_path,
                                                            segment.segment_id);
      if (!path || !insert_normalized(topology_paths, *path)) {
        result.status = SegmentedCleanupStatus::ConfigurationInvalid;
        return result;
      }
    }
    protected_paths = topology_paths;
    for (const auto &authority_path :
         {committer.handoff_.authority.selected_manifest_path,
          committer.handoff_.authority.selected_snapshot_path,
          committer.handoff_.authority.selected_catalog_path}) {
      if (!insert_normalized(protected_paths, authority_path)) {
        result.status = SegmentedCleanupStatus::ConfigurationInvalid;
        return result;
      }
    }
    for (const auto &primary :
         {snapshot_primary_path, catalog_primary_path, manifest_primary_path}) {
      const auto normalized = normalized_path(primary);
      if (!normalized || topology_paths.contains(*normalized)) {
        result.status = SegmentedCleanupStatus::ConfigurationInvalid;
        return result;
      }
    }
    for (const auto &record : result.artifacts) {
      const auto normalized = normalized_path(record.path);
      if (!normalized || protected_paths.contains(*normalized) ||
          !candidate_paths.insert(*normalized).second) {
        result.status = SegmentedCleanupStatus::ConfigurationInvalid;
        return result;
      }
    }
    for (const auto &segment : selected->catalog.segments) {
      if (segment.segment_id == active.segment_id + 1) {
        result.status = SegmentedCleanupStatus::ConfigurationInvalid;
        return result;
      }
    }

    bool complete = true;
    for (auto &record : result.artifacts) {
      record.disposition = remove_candidate(
          record.path,
          record.kind == SegmentedCleanupArtifactKind::OrphanSuccessor,
          record.observed_bytes);
      if (record.disposition == SegmentedCleanupDisposition::Removed ||
          record.disposition ==
              SegmentedCleanupDisposition::RemovedDirectorySyncFailed)
        ++result.removed_count;
      if (!safe_disposition(record.disposition)) {
        complete = false;
        ++result.refused_count;
      }
    }
    result.status = complete ? SegmentedCleanupStatus::Complete
                             : SegmentedCleanupStatus::Partial;
    return result;
  } catch (...) {
    result.status = SegmentedCleanupStatus::ConfigurationInvalid;
    return result;
  }
}

SegmentedRetentionPruneResult SegmentedArtifactCleanup::prune_retained(
    SegmentedJournalEventCommitter &committer,
    const std::string &snapshot_primary_path,
    const std::string &catalog_primary_path,
    const std::string &manifest_primary_path,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits,
    std::size_t retained_backup_count,
    journal::JournalSyncMode sync_mode) noexcept {
  SegmentedRetentionPruneResult result;
  try {
    constexpr std::size_t maximum_backups =
        journal::JournalSegmentCatalogFile::maximum_retention_count;
    if (retained_backup_count < 2 || retained_backup_count > maximum_backups ||
        snapshot_limits.active_order_capacity == 0) {
      result.status = SegmentedRetentionPruneStatus::ConfigurationInvalid;
      return result;
    }

    auto *owner = committer.handoff_.ownership.get();
    auto *live_state = committer.state();
    const auto *selected =
        committer.handoff_.authority.selected_catalog_identity
            ? &*committer.handoff_.authority.selected_catalog_identity
            : nullptr;
    if (!committer.ready() || owner == nullptr || owner->guard_fd_ < 0 ||
        !owner->writer_ || !owner->writer_->is_open() ||
        live_state == nullptr || committer.engine() == nullptr ||
        selected == nullptr || selected->catalog.segments.empty()) {
      result.status = SegmentedRetentionPruneStatus::CommitterUnavailable;
      return result;
    }
    if (!same_normalized_path(
            snapshot_primary_path,
            committer.handoff_.authority.selected_snapshot_path) ||
        !same_normalized_path(
            catalog_primary_path,
            committer.handoff_.authority.selected_catalog_path) ||
        !same_normalized_path(
            manifest_primary_path,
            committer.handoff_.authority.selected_manifest_path)) {
      result.status = SegmentedRetentionPruneStatus::ConfigurationInvalid;
      return result;
    }

    const auto &active = selected->catalog.segments.back();
    const auto expected_active = journal::JournalSegmentLayout::path(
        journal_base_path, active.segment_id);
    if (!expected_active ||
        active.state != journal::JournalSegmentState::Active ||
        active.segment_id != owner->active_segment_id_ ||
        *expected_active != owner->active_segment_path_ ||
        same_normalized_path(snapshot_primary_path, owner->guard_path_) ||
        same_normalized_path(catalog_primary_path, owner->guard_path_) ||
        same_normalized_path(manifest_primary_path, owner->guard_path_)) {
      result.status = SegmentedRetentionPruneStatus::ConfigurationInvalid;
      return result;
    }

    const auto primary_manifest =
        PersistenceManifestFile::restore(manifest_primary_path);
    const auto primary_catalog =
        journal::JournalSegmentCatalogFile::restore_identity(
            catalog_primary_path, journal_limits.catalog);
    const auto current_digest = committer.engine()->state_digest();
    if (!primary_manifest || !primary_manifest->segment_catalog ||
        !primary_catalog || *primary_catalog != *selected || !current_digest ||
        !manifest_authorizes_segment_catalog(*primary_manifest,
                                             *primary_catalog)) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedRetentionPruneStatus::AuthorityVerificationFailed;
      return result;
    }

    const auto current_sequence = live_state->last_journal_sequence;
    const auto current_source = live_state->source;
    const auto active_path = owner->active_segment_path_;
    bool restartable = false;
    bool writer_reopened = false;
    owner->writer_.reset();
    const auto verify_and_reopen = [&]() noexcept {
      try {
        const auto verified = TransactionalRestart::restore_segmented(
            snapshot_primary_path, *primary_manifest, *primary_catalog,
            journal_base_path, snapshot_limits, journal_limits);
        restartable =
            verified && verified.state &&
            verified.state->last_journal_sequence == current_sequence &&
            verified.state->source == current_source &&
            verified.state->state_digest == *current_digest;
      } catch (...) {
        restartable = false;
      }
      try {
        auto reopened = std::make_unique<journal::JournalFileWriter>(
            active_path, journal_limits.file, sync_mode, false);
        const auto writer_last = reopened->last_journal_sequence();
        const bool sequence_matches =
            (writer_last && *writer_last == current_sequence) ||
            (!writer_last &&
             committer.handoff_.authority.selected_checkpoint_sequence &&
             *committer.handoff_.authority.selected_checkpoint_sequence ==
                 current_sequence);
        writer_reopened = reopened->is_open() && sequence_matches;
        if (writer_reopened)
          owner->writer_ = std::move(reopened);
      } catch (...) {
        writer_reopened = false;
      }
    };
    verify_and_reopen();
    if (!writer_reopened) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status = SegmentedRetentionPruneStatus::ActiveWriterReopenFailed;
      return result;
    }
    if (!restartable) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedRetentionPruneStatus::AuthorityVerificationFailed;
      return result;
    }

    std::vector<PersistenceManifest> protected_manifests;
    protected_manifests.reserve(retained_backup_count + 1);
    protected_manifests.push_back(*primary_manifest);
    for (std::size_t index = 1; index <= retained_backup_count; ++index) {
      const auto retained = PersistenceManifestFile::restore(
          backup_path(manifest_primary_path, index));
      if (retained && retained->segment_catalog)
        protected_manifests.push_back(*retained);
    }

    std::vector<SnapshotObservation> snapshots;
    std::vector<CatalogObservation> catalogs;
    snapshots.reserve(maximum_backups + 1);
    catalogs.reserve(maximum_backups + 1);
    for (std::size_t index = 0; index <= maximum_backups; ++index) {
      const auto snapshot_path =
          index == 0 ? snapshot_primary_path
                     : backup_path(snapshot_primary_path, index);
      if (const auto bytes = regular_file_size(snapshot_path)) {
        snapshots.push_back({index, snapshot_path,
                             CompleteSnapshotFile::inspect_identity(
                                 snapshot_path, snapshot_limits),
                             *bytes});
      }
      const auto catalog_path = index == 0
                                    ? catalog_primary_path
                                    : backup_path(catalog_primary_path, index);
      if (const auto bytes = regular_file_size(catalog_path)) {
        catalogs.push_back(
            {index, catalog_path,
             journal::JournalSegmentCatalogFile::restore_identity(
                 catalog_path, journal_limits.catalog),
             *bytes});
      }
    }

    result.artifacts.reserve((maximum_backups - retained_backup_count) * 3);
    bool complete = true;
    bool block_data_pruning = false;
    for (std::size_t index = maximum_backups; index > retained_backup_count;
         --index) {
      SegmentedRetentionPruneRecord record{
          SegmentedRetentionArtifactKind::ManifestBackup, index,
          backup_path(manifest_primary_path, index)};
      const auto retained_manifest =
          PersistenceManifestFile::restore(record.path);
      record.disposition =
          remove_candidate(record.path, false, record.observed_bytes);
      if (record.disposition == SegmentedCleanupDisposition::Removed ||
          record.disposition ==
              SegmentedCleanupDisposition::RemovedDirectorySyncFailed)
        ++result.removed_count;
      if (!safe_disposition(record.disposition)) {
        complete = false;
        ++result.refused_count;
        if (retained_manifest && retained_manifest->segment_catalog)
          protected_manifests.push_back(*retained_manifest);
        else
          block_data_pruning = true;
      }
      result.artifacts.push_back(std::move(record));
    }

    std::unordered_set<std::string> protected_snapshot_paths;
    std::unordered_set<std::string> protected_catalog_paths;
    const auto protect_required = [&](const auto &observations,
                                      const PersistenceManifest &manifest,
                                      auto matches, auto &protected_paths) {
      const bool available_within_limit =
          std::any_of(observations.begin(), observations.end(),
                      [&](const auto &observation) {
                        return observation.index <= retained_backup_count &&
                               observation.identity &&
                               matches(manifest, *observation.identity);
                      });
      if (available_within_limit)
        return;
      const auto required =
          std::find_if(observations.begin(), observations.end(),
                       [&](const auto &observation) {
                         return observation.index > retained_backup_count &&
                                observation.identity &&
                                matches(manifest, *observation.identity);
                       });
      if (required != observations.end()) {
        const auto normalized = normalized_path(required->path);
        if (normalized)
          protected_paths.insert(*normalized);
      }
    };
    for (const auto &manifest : protected_manifests) {
      protect_required(snapshots, manifest, snapshot_matches,
                       protected_snapshot_paths);
      protect_required(catalogs, manifest, catalog_matches,
                       protected_catalog_paths);
    }

    const auto prune_data = [&](SegmentedRetentionArtifactKind kind,
                                const std::string &primary,
                                const auto &protected_paths) {
      for (std::size_t index = maximum_backups; index > retained_backup_count;
           --index) {
        SegmentedRetentionPruneRecord record{kind, index,
                                             backup_path(primary, index)};
        const auto normalized = normalized_path(record.path);
        const auto bytes = regular_file_size(record.path);
        if (bytes && (block_data_pruning ||
                      (normalized && protected_paths.contains(*normalized)))) {
          record.disposition =
              SegmentedCleanupDisposition::RequiredByRetainedAuthority;
          record.observed_bytes = *bytes;
          ++result.retained_dependency_count;
        } else {
          record.disposition =
              remove_candidate(record.path, false, record.observed_bytes);
          if (record.disposition == SegmentedCleanupDisposition::Removed ||
              record.disposition ==
                  SegmentedCleanupDisposition::RemovedDirectorySyncFailed)
            ++result.removed_count;
          if (!safe_disposition(record.disposition)) {
            complete = false;
            ++result.refused_count;
          }
        }
        result.artifacts.push_back(std::move(record));
      }
    };
    prune_data(SegmentedRetentionArtifactKind::SnapshotBackup,
               snapshot_primary_path, protected_snapshot_paths);
    prune_data(SegmentedRetentionArtifactKind::CatalogBackup,
               catalog_primary_path, protected_catalog_paths);

    result.status = complete ? SegmentedRetentionPruneStatus::Complete
                             : SegmentedRetentionPruneStatus::Partial;
    return result;
  } catch (...) {
    result.status = SegmentedRetentionPruneStatus::ConfigurationInvalid;
    return result;
  }
}

} // namespace core
