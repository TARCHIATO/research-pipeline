#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/PersistenceBoundaryObserver.h"
#include "core/SegmentedReclamationPlan.h"

namespace core {

struct CompleteSnapshotLimits;

enum class SegmentedReclamationExecutionStatus : std::uint8_t {
  Removed,
  NothingToReclaim,
  ConfigurationInvalid,
  CommitterUnavailable,
  PlanFailed,
  PrimaryAuthorityMismatch,
  PreDeleteVerificationFailed,
  CandidateChanged,
  CandidateLockUnavailable,
  CandidateUnlinkFailed,
  DirectorySyncFailed,
  PostDeleteVerificationFailed,
  ActiveWriterReopenFailed,
  UnsupportedPlatform,
};

struct SegmentedReclamationExecutionResult final {
  SegmentedReclamationExecutionStatus status =
      SegmentedReclamationExecutionStatus::ConfigurationInvalid;
  SegmentedReclamationPlanStatus plan_status =
      SegmentedReclamationPlanStatus::ConfigurationInvalid;
  std::optional<SegmentedReclamationRecord> candidate;
  bool removed = false;
  bool pre_delete_restart_verified = false;
  bool post_delete_restart_verified = false;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedReclamationExecutionStatus::Removed ||
           status == SegmentedReclamationExecutionStatus::NothingToReclaim;
  }
};

// Both run limits must be explicit and non-zero. Retention applies only to
// unreferenced candidates; every catalog-referenced segment remains protected
// independently by the planner.
struct SegmentedReclamationPolicy final {
  std::uint64_t maximum_segments_per_run = 0;
  std::uint64_t maximum_bytes_per_run = 0;
  std::uint64_t minimum_reclaimable_segments_to_retain = 0;
};

enum class SegmentedReclamationBatchStatus : std::uint8_t {
  RetentionSatisfied,
  SegmentLimitReached,
  ByteLimitReached,
  PolicyInvalid,
  PlanFailed,
  ExecutionFailed,
};

struct SegmentedReclamationBatchResult final {
  SegmentedReclamationBatchStatus status =
      SegmentedReclamationBatchStatus::PolicyInvalid;
  SegmentedReclamationPlanStatus plan_status =
      SegmentedReclamationPlanStatus::ConfigurationInvalid;
  std::vector<SegmentedReclamationRecord> removed_segments;
  std::optional<SegmentedReclamationRecord> next_candidate;
  std::optional<SegmentedReclamationExecutionResult> last_execution;
  std::uint64_t removed_bytes = 0;
  std::uint64_t remaining_reclaimable_segments = 0;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedReclamationBatchStatus::RetentionSatisfied ||
           status == SegmentedReclamationBatchStatus::SegmentLimitReached ||
           status == SegmentedReclamationBatchStatus::ByteLimitReached;
  }
};

// Removes only oldest unreferenced canonical segments. Runtime callers must not
// invoke this isolated foundation until target-filesystem evidence is
// available.
class SegmentedReclamationExecutor final {
public:
  [[nodiscard]] static SegmentedReclamationExecutionResult execute_one(
      SegmentedJournalEventCommitter &committer,
      const std::string &snapshot_primary_path,
      const std::string &catalog_primary_path,
      const std::string &manifest_primary_path,
      const std::string &journal_base_path,
      const CompleteSnapshotLimits &snapshot_limits,
      const journal::SegmentedJournalLimits &journal_limits = {},
      journal::JournalSyncMode sync_mode = journal::JournalSyncMode::Data,
      IPersistenceBoundaryObserver *boundary_observer = nullptr) noexcept;

  [[nodiscard]] static SegmentedReclamationBatchResult execute_bounded(
      SegmentedJournalEventCommitter &committer,
      const std::string &snapshot_primary_path,
      const std::string &catalog_primary_path,
      const std::string &manifest_primary_path,
      const std::string &journal_base_path,
      const CompleteSnapshotLimits &snapshot_limits,
      const SegmentedReclamationPolicy &policy,
      const journal::SegmentedJournalLimits &journal_limits = {},
      journal::JournalSyncMode sync_mode = journal::JournalSyncMode::Data,
      IPersistenceBoundaryObserver *boundary_observer = nullptr) noexcept;

private:
  [[nodiscard]] static SegmentedReclamationExecutionResult
  execute_required_candidate(
      SegmentedJournalEventCommitter &committer,
      const std::string &snapshot_primary_path,
      const std::string &catalog_primary_path,
      const std::string &manifest_primary_path,
      const std::string &journal_base_path,
      const CompleteSnapshotLimits &snapshot_limits,
      const journal::SegmentedJournalLimits &journal_limits,
      journal::JournalSyncMode sync_mode,
      IPersistenceBoundaryObserver *boundary_observer,
      const SegmentedReclamationRecord *required_candidate) noexcept;
};

} // namespace core
