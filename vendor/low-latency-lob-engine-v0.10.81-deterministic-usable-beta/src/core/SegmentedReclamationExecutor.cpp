#include "core/SegmentedReclamationExecutor.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <memory>
#include <optional>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "core/SegmentCatalogAuthority.h"
#include "core/SegmentedEventCommitter.h"
#include "core/TransactionalRestart.h"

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
    absolute = absolute.lexically_normal();
    const auto normalized = absolute.string();
    if (normalized.size() >= journal::JournalSegmentLayout::maximum_path_bytes)
      return std::nullopt;
    return normalized;
  } catch (...) {
    return std::nullopt;
  }
}

bool same_path(const std::string &left, const std::string &right) noexcept {
  const auto normalized_left = normalized_path(left);
  const auto normalized_right = normalized_path(right);
  return normalized_left && normalized_right &&
         *normalized_left == *normalized_right;
}

enum class RemovalStatus : std::uint8_t {
  Removed,
  RemovedDirectorySyncFailed,
  Changed,
  LockUnavailable,
  UnlinkFailed,
  UnsupportedPlatform,
};

#ifndef _WIN32
bool synchronize_parent(const std::string &path,
                        IPersistenceBoundaryObserver *observer) noexcept {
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
    const bool synced =
        !(observer != nullptr &&
          observer->fail(PersistenceOperation::ReclamationDirectorySync)) &&
        ::fsync(fd) == 0;
    const bool close_failed =
        observer != nullptr &&
        observer->fail(PersistenceOperation::ReclamationDirectoryClose);
    const bool closed = ::close(fd) == 0;
    if (!synced || !closed || close_failed)
      return false;
    if (observer != nullptr)
      observer->reached(PersistenceBoundary::ReclamationDirectorySynced);
    return true;
  } catch (...) {
    return false;
  }
}
#endif

RemovalStatus
remove_locked_candidate(const SegmentedReclamationRecord &candidate,
                        IPersistenceBoundaryObserver *observer) noexcept {
#ifndef _WIN32
  struct stat observed{};
  if (::lstat(candidate.path.c_str(), &observed) != 0 ||
      !S_ISREG(observed.st_mode) || observed.st_size < 0 ||
      static_cast<std::uint64_t>(observed.st_size) !=
          candidate.observed_bytes) {
    return RemovalStatus::Changed;
  }
  int flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
  flags |= O_NOFOLLOW;
#endif
  const int fd = ::open(candidate.path.c_str(), flags);
  if (fd < 0)
    return errno == ELOOP ? RemovalStatus::Changed
                          : RemovalStatus::UnlinkFailed;
  struct stat opened{};
  if (::fstat(fd, &opened) != 0 || !S_ISREG(opened.st_mode) ||
      opened.st_dev != observed.st_dev || opened.st_ino != observed.st_ino ||
      opened.st_size < 0 ||
      static_cast<std::uint64_t>(opened.st_size) != candidate.observed_bytes) {
    (void)::close(fd);
    return RemovalStatus::Changed;
  }
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    const int lock_error = errno;
    (void)::close(fd);
    return lock_error == EWOULDBLOCK || lock_error == EAGAIN
               ? RemovalStatus::LockUnavailable
               : RemovalStatus::UnlinkFailed;
  }
  struct stat locked{};
  struct stat current{};
  const bool unchanged =
      ::fstat(fd, &locked) == 0 && S_ISREG(locked.st_mode) &&
      locked.st_dev == opened.st_dev && locked.st_ino == opened.st_ino &&
      locked.st_size >= 0 &&
      static_cast<std::uint64_t>(locked.st_size) == candidate.observed_bytes &&
      ::lstat(candidate.path.c_str(), &current) == 0 &&
      S_ISREG(current.st_mode) && current.st_dev == opened.st_dev &&
      current.st_ino == opened.st_ino && current.st_size == locked.st_size;
  if (!unchanged) {
    (void)::flock(fd, LOCK_UN);
    (void)::close(fd);
    return RemovalStatus::Changed;
  }
  if (observer != nullptr)
    observer->reached(PersistenceBoundary::ReclamationCandidateLocked);
  const bool unlink_failed =
      observer != nullptr &&
      observer->fail(PersistenceOperation::ReclamationCandidateUnlink);
  if (unlink_failed || ::unlink(candidate.path.c_str()) != 0) {
    (void)::flock(fd, LOCK_UN);
    (void)::close(fd);
    return RemovalStatus::UnlinkFailed;
  }
  if (observer != nullptr)
    observer->reached(PersistenceBoundary::ReclamationCandidateUnlinked);
  const bool parent_synced = synchronize_parent(candidate.path, observer);
  (void)::flock(fd, LOCK_UN);
  const bool closed = ::close(fd) == 0;
  return parent_synced && closed ? RemovalStatus::Removed
                                 : RemovalStatus::RemovedDirectorySyncFailed;
#else
  (void)candidate;
  (void)observer;
  return RemovalStatus::UnsupportedPlatform;
#endif
}

const SegmentedReclamationRecord *
oldest_candidate(const SegmentedReclamationPlanResult &plan) noexcept {
  const auto found = std::find_if(
      plan.segments.begin(), plan.segments.end(), [](const auto &record) {
        return record.disposition ==
               SegmentedReclamationDisposition::Reclaimable;
      });
  return found == plan.segments.end() ? nullptr : &*found;
}

bool restart_matches(const std::string &snapshot_path,
                     const PersistenceManifest &manifest,
                     const journal::JournalSegmentCatalogIdentity &catalog,
                     const std::string &journal_base_path,
                     const CompleteSnapshotLimits &snapshot_limits,
                     const journal::SegmentedJournalLimits &journal_limits,
                     const std::optional<StateDigest> &expected_digest,
                     std::uint64_t expected_sequence,
                     const std::optional<lob::domain::SourceIdentity>
                         &expected_source) noexcept {
  try {
    const auto restarted = TransactionalRestart::restore_segmented(
        snapshot_path, manifest, catalog, journal_base_path, snapshot_limits,
        journal_limits);
    return expected_digest && restarted && restarted.state &&
           restarted.state->last_journal_sequence == expected_sequence &&
           restarted.state->source == expected_source &&
           restarted.state->state_digest == *expected_digest;
  } catch (...) {
    return false;
  }
}

std::unique_ptr<journal::JournalFileWriter> open_validated_writer(
    const std::string &active_segment_path,
    const journal::SegmentedJournalLimits &journal_limits,
    journal::JournalSyncMode sync_mode, std::uint64_t expected_sequence,
    const std::optional<std::uint64_t> &checkpoint_sequence) noexcept {
  try {
    auto reopened = std::make_unique<journal::JournalFileWriter>(
        active_segment_path, journal_limits.file, sync_mode, false);
    const auto writer_last = reopened->last_journal_sequence();
    const bool sequence_matches =
        (writer_last && *writer_last == expected_sequence) ||
        (!writer_last && checkpoint_sequence &&
         *checkpoint_sequence == expected_sequence);
    if (!reopened->is_open() || !sequence_matches)
      return nullptr;
    return reopened;
  } catch (...) {
    return nullptr;
  }
}

SegmentedReclamationExecutionResult
simple_failure(SegmentedReclamationExecutionStatus status) noexcept {
  SegmentedReclamationExecutionResult result;
  result.status = status;
  return result;
}

bool valid_policy(const SegmentedReclamationPolicy &policy) noexcept {
  return policy.maximum_segments_per_run > 0 &&
         policy.maximum_segments_per_run <=
             SegmentedReclamationPlanner::maximum_observed_segments &&
         policy.maximum_bytes_per_run > 0 &&
         policy.minimum_reclaimable_segments_to_retain <=
             SegmentedReclamationPlanner::maximum_observed_segments;
}

} // namespace

SegmentedReclamationExecutionResult SegmentedReclamationExecutor::execute_one(
    SegmentedJournalEventCommitter &committer,
    const std::string &snapshot_primary_path,
    const std::string &catalog_primary_path,
    const std::string &manifest_primary_path,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits,
    journal::JournalSyncMode sync_mode,
    IPersistenceBoundaryObserver *boundary_observer) noexcept {
  return execute_required_candidate(
      committer, snapshot_primary_path, catalog_primary_path,
      manifest_primary_path, journal_base_path, snapshot_limits, journal_limits,
      sync_mode, boundary_observer, nullptr);
}

SegmentedReclamationExecutionResult
SegmentedReclamationExecutor::execute_required_candidate(
    SegmentedJournalEventCommitter &committer,
    const std::string &snapshot_primary_path,
    const std::string &catalog_primary_path,
    const std::string &manifest_primary_path,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits,
    journal::JournalSyncMode sync_mode,
    IPersistenceBoundaryObserver *boundary_observer,
    const SegmentedReclamationRecord *required_candidate) noexcept {
  SegmentedReclamationExecutionResult result;
  try {
    auto *owner = committer.handoff_.ownership.get();
    auto *state = committer.state();
    const auto *selected =
        committer.handoff_.authority.selected_catalog_identity
            ? &*committer.handoff_.authority.selected_catalog_identity
            : nullptr;
    if (!committer.ready() || owner == nullptr || owner->guard_fd_ < 0 ||
        !owner->writer_ || !owner->writer_->is_open() || state == nullptr ||
        committer.engine() == nullptr || selected == nullptr ||
        selected->catalog.segments.empty()) {
      return simple_failure(
          SegmentedReclamationExecutionStatus::CommitterUnavailable);
    }
    if (!same_path(snapshot_primary_path,
                   committer.handoff_.authority.selected_snapshot_path) ||
        !same_path(catalog_primary_path,
                   committer.handoff_.authority.selected_catalog_path) ||
        !same_path(manifest_primary_path,
                   committer.handoff_.authority.selected_manifest_path)) {
      return simple_failure(
          SegmentedReclamationExecutionStatus::ConfigurationInvalid);
    }

    auto initial_plan = SegmentedReclamationPlanner::plan(
        committer, catalog_primary_path, manifest_primary_path,
        journal_base_path, journal_limits);
    result.plan_status = initial_plan.status;
    if (!initial_plan) {
      result.status = SegmentedReclamationExecutionStatus::PlanFailed;
      return result;
    }
    const auto *initial_candidate = oldest_candidate(initial_plan);
    if (initial_candidate == nullptr) {
      result.status = SegmentedReclamationExecutionStatus::NothingToReclaim;
      return result;
    }
    if (required_candidate != nullptr &&
        (initial_candidate->segment_id != required_candidate->segment_id ||
         initial_candidate->path != required_candidate->path ||
         initial_candidate->observed_bytes !=
             required_candidate->observed_bytes)) {
      result.status = SegmentedReclamationExecutionStatus::CandidateChanged;
      return result;
    }

    const auto manifest =
        PersistenceManifestFile::restore(manifest_primary_path);
    const auto catalog = journal::JournalSegmentCatalogFile::restore_identity(
        catalog_primary_path, journal_limits.catalog);
    const auto expected_digest = committer.engine()->state_digest();
    const auto expected_sequence = state->last_journal_sequence;
    const auto expected_source = state->source;
    const auto checkpoint_sequence =
        committer.handoff_.authority.selected_checkpoint_sequence;
    const auto reopen_active_writer = [&]() noexcept {
      auto reopened = open_validated_writer(
          owner->active_segment_path_, journal_limits, sync_mode,
          expected_sequence, checkpoint_sequence);
      if (!reopened)
        return false;
      owner->writer_ = std::move(reopened);
      return true;
    };
    const auto reopen_with_evidence =
        [&](PersistenceOperation operation,
            PersistenceBoundary boundary) noexcept {
          if (boundary_observer != nullptr &&
              boundary_observer->fail(operation))
            return false;
          if (!reopen_active_writer())
            return false;
          if (boundary_observer != nullptr)
            boundary_observer->reached(boundary);
          return true;
        };
    if (!manifest || !manifest->segment_catalog || !catalog ||
        *catalog != *selected ||
        !manifest_authorizes_segment_catalog(*manifest, *catalog) ||
        !expected_digest) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedReclamationExecutionStatus::PrimaryAuthorityMismatch;
      return result;
    }

    owner->writer_.reset();
    result.pre_delete_restart_verified =
        !(boundary_observer != nullptr &&
          boundary_observer->fail(
              PersistenceOperation::ReclamationPreDeleteRestart)) &&
        restart_matches(snapshot_primary_path, *manifest, *catalog,
                        journal_base_path, snapshot_limits, journal_limits,
                        expected_digest, expected_sequence, expected_source);
    if (result.pre_delete_restart_verified && boundary_observer != nullptr) {
      boundary_observer->reached(
          PersistenceBoundary::ReclamationPreDeleteRestartVerified);
    }
    if (!reopen_with_evidence(
            PersistenceOperation::ReclamationPreDeleteWriterReopen,
            PersistenceBoundary::ReclamationPreDeleteWriterReopened)) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedReclamationExecutionStatus::ActiveWriterReopenFailed;
      return result;
    }
    if (!result.pre_delete_restart_verified) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedReclamationExecutionStatus::PreDeleteVerificationFailed;
      return result;
    }

    auto final_plan = SegmentedReclamationPlanner::plan(
        committer, catalog_primary_path, manifest_primary_path,
        journal_base_path, journal_limits);
    result.plan_status = final_plan.status;
    if (!final_plan) {
      result.status = SegmentedReclamationExecutionStatus::PlanFailed;
      return result;
    }
    const auto *candidate = oldest_candidate(final_plan);
    if (candidate == nullptr) {
      result.status = SegmentedReclamationExecutionStatus::NothingToReclaim;
      return result;
    }
    result.candidate = *candidate;
    if (candidate->segment_id != initial_candidate->segment_id ||
        candidate->path != initial_candidate->path ||
        candidate->observed_bytes != initial_candidate->observed_bytes) {
      result.status = SegmentedReclamationExecutionStatus::CandidateChanged;
      return result;
    }
    const auto canonical = journal::JournalSegmentLayout::path(
        journal_base_path, candidate->segment_id);
    if (!canonical || !same_path(*canonical, candidate->path)) {
      result.status = SegmentedReclamationExecutionStatus::CandidateChanged;
      return result;
    }

    owner->writer_.reset();
    const auto removal = remove_locked_candidate(*candidate, boundary_observer);
    if (removal != RemovalStatus::Removed &&
        removal != RemovalStatus::RemovedDirectorySyncFailed) {
      if (!reopen_active_writer()) {
        committer.status_ = JournalCommitterStatus::Failed;
        result.status =
            SegmentedReclamationExecutionStatus::ActiveWriterReopenFailed;
        return result;
      }
      switch (removal) {
      case RemovalStatus::Changed:
        result.status = SegmentedReclamationExecutionStatus::CandidateChanged;
        break;
      case RemovalStatus::LockUnavailable:
        result.status =
            SegmentedReclamationExecutionStatus::CandidateLockUnavailable;
        break;
      case RemovalStatus::UnsupportedPlatform:
        result.status =
            SegmentedReclamationExecutionStatus::UnsupportedPlatform;
        break;
      default:
        result.status =
            SegmentedReclamationExecutionStatus::CandidateUnlinkFailed;
        break;
      }
      return result;
    }

    result.removed = true;
    result.post_delete_restart_verified =
        !(boundary_observer != nullptr &&
          boundary_observer->fail(
              PersistenceOperation::ReclamationPostDeleteRestart)) &&
        restart_matches(snapshot_primary_path, *manifest, *catalog,
                        journal_base_path, snapshot_limits, journal_limits,
                        expected_digest, expected_sequence, expected_source);
    if (result.post_delete_restart_verified && boundary_observer != nullptr) {
      boundary_observer->reached(
          PersistenceBoundary::ReclamationPostDeleteRestartVerified);
    }
    const bool writer_reopened = reopen_with_evidence(
        PersistenceOperation::ReclamationPostDeleteWriterReopen,
        PersistenceBoundary::ReclamationPostDeleteWriterReopened);
    if (!writer_reopened) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedReclamationExecutionStatus::ActiveWriterReopenFailed;
      return result;
    }
    if (!result.post_delete_restart_verified) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedReclamationExecutionStatus::PostDeleteVerificationFailed;
      return result;
    }
    if (removal == RemovalStatus::RemovedDirectorySyncFailed) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status = SegmentedReclamationExecutionStatus::DirectorySyncFailed;
      return result;
    }
    result.status = SegmentedReclamationExecutionStatus::Removed;
    return result;
  } catch (...) {
    committer.status_ = JournalCommitterStatus::Failed;
    result.status =
        SegmentedReclamationExecutionStatus::PostDeleteVerificationFailed;
    return result;
  }
}

SegmentedReclamationBatchResult SegmentedReclamationExecutor::execute_bounded(
    SegmentedJournalEventCommitter &committer,
    const std::string &snapshot_primary_path,
    const std::string &catalog_primary_path,
    const std::string &manifest_primary_path,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const SegmentedReclamationPolicy &policy,
    const journal::SegmentedJournalLimits &journal_limits,
    journal::JournalSyncMode sync_mode,
    IPersistenceBoundaryObserver *boundary_observer) noexcept {
  SegmentedReclamationBatchResult result;
  try {
    if (!valid_policy(policy))
      return result;
    result.removed_segments.reserve(
        static_cast<std::size_t>(policy.maximum_segments_per_run));
    while (true) {
      const auto plan = SegmentedReclamationPlanner::plan(
          committer, catalog_primary_path, manifest_primary_path,
          journal_base_path, journal_limits);
      result.plan_status = plan.status;
      if (!plan) {
        result.status = SegmentedReclamationBatchStatus::PlanFailed;
        return result;
      }
      result.remaining_reclaimable_segments = plan.reclaimable_segment_count;
      const auto *candidate = oldest_candidate(plan);
      if (candidate == nullptr ||
          plan.reclaimable_segment_count <=
              policy.minimum_reclaimable_segments_to_retain) {
        result.status = SegmentedReclamationBatchStatus::RetentionSatisfied;
        result.next_candidate.reset();
        return result;
      }
      result.next_candidate = *candidate;
      if (result.removed_segments.size() >= policy.maximum_segments_per_run) {
        result.status = SegmentedReclamationBatchStatus::SegmentLimitReached;
        return result;
      }
      if (result.removed_bytes > policy.maximum_bytes_per_run ||
          candidate->observed_bytes >
              policy.maximum_bytes_per_run - result.removed_bytes) {
        result.status = SegmentedReclamationBatchStatus::ByteLimitReached;
        return result;
      }

      auto execution = execute_required_candidate(
          committer, snapshot_primary_path, catalog_primary_path,
          manifest_primary_path, journal_base_path, snapshot_limits,
          journal_limits, sync_mode, boundary_observer, candidate);
      if (execution.removed && execution.candidate) {
        result.removed_bytes += execution.candidate->observed_bytes;
        result.removed_segments.push_back(std::move(*result.next_candidate));
        result.next_candidate.reset();
        if (result.remaining_reclaimable_segments > 0)
          --result.remaining_reclaimable_segments;
      }
      result.last_execution = std::move(execution);
      if (result.last_execution->status ==
          SegmentedReclamationExecutionStatus::Removed) {
        continue;
      }
      if (result.last_execution->status ==
          SegmentedReclamationExecutionStatus::NothingToReclaim) {
        result.status = SegmentedReclamationBatchStatus::RetentionSatisfied;
        result.next_candidate.reset();
        result.remaining_reclaimable_segments = 0;
        return result;
      }
      result.status = SegmentedReclamationBatchStatus::ExecutionFailed;
      if (result.last_execution->candidate && !result.last_execution->removed)
        result.next_candidate = result.last_execution->candidate;
      else
        result.next_candidate.reset();
      return result;
    }
  } catch (...) {
    result.status = SegmentedReclamationBatchStatus::ExecutionFailed;
    return result;
  }
}

} // namespace core
