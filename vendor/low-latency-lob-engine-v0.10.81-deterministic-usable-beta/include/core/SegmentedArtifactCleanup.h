#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace core {

class SegmentedJournalEventCommitter;
struct CompleteSnapshotLimits;
namespace journal {
enum class JournalSyncMode : std::uint8_t;
struct SegmentedJournalLimits;
} // namespace journal

enum class SegmentedCleanupArtifactKind : std::uint8_t {
  SnapshotTemporary,
  CatalogTemporary,
  ManifestTemporary,
  OrphanSuccessor,
};

enum class SegmentedCleanupDisposition : std::uint8_t {
  Absent,
  Removed,
  RemovedDirectorySyncFailed,
  NonEmptyRefused,
  UnsafeTypeRefused,
  OwnershipUnavailable,
  RequiredByRetainedAuthority,
  IoFailure,
};

enum class SegmentedCleanupStatus : std::uint8_t {
  Complete,
  Partial,
  ConfigurationInvalid,
  CommitterUnavailable,
};

struct SegmentedCleanupRecord final {
  SegmentedCleanupArtifactKind kind =
      SegmentedCleanupArtifactKind::SnapshotTemporary;
  std::string path;
  SegmentedCleanupDisposition disposition = SegmentedCleanupDisposition::Absent;
  std::uint64_t observed_bytes = 0;
};

struct SegmentedCleanupResult final {
  SegmentedCleanupStatus status = SegmentedCleanupStatus::ConfigurationInvalid;
  std::array<SegmentedCleanupRecord, 4> artifacts{};
  std::uint64_t removed_count = 0;
  std::uint64_t refused_count = 0;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedCleanupStatus::Complete;
  }
};

enum class SegmentedRetentionArtifactKind : std::uint8_t {
  ManifestBackup,
  SnapshotBackup,
  CatalogBackup,
};

enum class SegmentedRetentionPruneStatus : std::uint8_t {
  Complete,
  Partial,
  ConfigurationInvalid,
  CommitterUnavailable,
  AuthorityVerificationFailed,
  ActiveWriterReopenFailed,
};

struct SegmentedRetentionPruneRecord final {
  SegmentedRetentionArtifactKind kind =
      SegmentedRetentionArtifactKind::ManifestBackup;
  std::size_t backup_index = 0;
  std::string path;
  SegmentedCleanupDisposition disposition = SegmentedCleanupDisposition::Absent;
  std::uint64_t observed_bytes = 0;
};

struct SegmentedRetentionPruneResult final {
  SegmentedRetentionPruneStatus status =
      SegmentedRetentionPruneStatus::ConfigurationInvalid;
  std::vector<SegmentedRetentionPruneRecord> artifacts;
  std::uint64_t removed_count = 0;
  std::uint64_t retained_dependency_count = 0;
  std::uint64_t refused_count = 0;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedRetentionPruneStatus::Complete;
  }
};

// Removes only unpublished temporary files and the canonical empty successor
// while the committer retains exclusive ownership of the segmented topology.
class SegmentedArtifactCleanup final {
public:
  [[nodiscard]] static SegmentedCleanupResult
  cleanup(SegmentedJournalEventCommitter &committer,
          const std::string &snapshot_primary_path,
          const std::string &catalog_primary_path,
          const std::string &manifest_primary_path,
          const std::string &journal_base_path) noexcept;

  // Verifies the exact primary authority by a complete private restart before
  // pruning backup suffixes above retained_backup_count. Dependencies still
  // required by a retained manifest are never removed.
  [[nodiscard]] static SegmentedRetentionPruneResult
  prune_retained(SegmentedJournalEventCommitter &committer,
                 const std::string &snapshot_primary_path,
                 const std::string &catalog_primary_path,
                 const std::string &manifest_primary_path,
                 const std::string &journal_base_path,
                 const CompleteSnapshotLimits &snapshot_limits,
                 const journal::SegmentedJournalLimits &journal_limits,
                 std::size_t retained_backup_count,
                 journal::JournalSyncMode sync_mode) noexcept;
};

} // namespace core
