#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/NormalizedEventCommitter.h"
#include "core/SegmentedRuntimeHandoff.h"

namespace core {

class SegmentedArtifactCleanup;
class SegmentedCatalogCompactor;
class SegmentedReclamationExecutor;
class SegmentedReclamationPlanner;

enum class SegmentedRotationPreparationStatus : std::uint8_t {
  NotAttempted,
  Prepared,
  CommitterUnavailable,
  ConfigurationInvalid,
  CatalogMismatch,
  ActiveSegmentEmpty,
  ActiveSegmentInvalid,
  SuccessorUnavailable,
};

enum class SegmentedRotationPublicationStatus : std::uint8_t {
  NotAttempted,
  Published,
  CommitterUnavailable,
  ConfigurationInvalid,
  SnapshotPublishFailed,
  SnapshotVerificationFailed,
  CatalogPublishFailed,
  CatalogVerificationFailed,
  ManifestPublishFailed,
  AuthorityVerificationFailed,
  SuccessorReopenFailed,
};

// Owns one successfully restored segmented state and its active writer. The
// topology guard acquired by SegmentedRuntimeHandoff therefore remains held
// for the complete commit lifetime.
class SegmentedJournalEventCommitter final : public INormalizedEventCommitter {
public:
  explicit SegmentedJournalEventCommitter(
      SegmentedRuntimeHandoffResult &&handoff);

  SegmentedJournalEventCommitter(const SegmentedJournalEventCommitter &) =
      delete;
  SegmentedJournalEventCommitter &
  operator=(const SegmentedJournalEventCommitter &) = delete;
  SegmentedJournalEventCommitter(SegmentedJournalEventCommitter &&) = delete;
  SegmentedJournalEventCommitter &
  operator=(SegmentedJournalEventCommitter &&) = delete;

  [[nodiscard]] bool
  commit(const lob::domain::NormalizedEvent &event) noexcept override;

  // Stops accepted-event commits and prepares, but does not publish, the next
  // catalog generation. A successful result must remain unpublished until a
  // later crash-safe authority transaction is completed.
  [[nodiscard]] bool
  prepare_rotation(const std::string &journal_base_path,
                   const journal::SegmentedJournalLimits &limits = {},
                   journal::JournalSyncMode sync_mode =
                       journal::JournalSyncMode::Data) noexcept;

  // Publishes snapshot and catalog first, then the manifest as the sole
  // authority switch. Any failure is sticky and requires restart.
  [[nodiscard]] bool publish_prepared_rotation(
      const std::string &snapshot_path, const std::string &catalog_path,
      const std::string &manifest_path, const std::string &journal_base_path,
      const CompleteSnapshotLimits &snapshot_limits,
      const journal::SegmentedJournalLimits &journal_limits = {},
      std::size_t retention_count = 2,
      journal::JournalSyncMode sync_mode = journal::JournalSyncMode::Data,
      IPersistenceBoundaryObserver *boundary_observer = nullptr) noexcept;

  [[nodiscard]] bool ready() const noexcept;
  [[nodiscard]] bool failed() const noexcept {
    return status_ == JournalCommitterStatus::Failed;
  }
  [[nodiscard]] JournalCommitterStatus status() const noexcept {
    return status_;
  }
  [[nodiscard]] SegmentedRuntimeHandoffStatus handoff_status() const noexcept {
    return handoff_.status;
  }
  [[nodiscard]] SegmentedRotationPreparationStatus
  rotation_preparation_status() const noexcept {
    return rotation_preparation_status_;
  }
  [[nodiscard]] SegmentedRotationPublicationStatus
  rotation_publication_status() const noexcept {
    return rotation_publication_status_;
  }
  [[nodiscard]] const std::optional<PersistenceManifest> &
  published_manifest() const noexcept {
    return published_manifest_;
  }
  [[nodiscard]] const journal::JournalSegmentCatalogIdentity *
  prepared_catalog_identity() const noexcept {
    return prepared_catalog_identity_ ? &*prepared_catalog_identity_ : nullptr;
  }
  [[nodiscard]] std::uint64_t committed_events() const noexcept {
    return committed_events_;
  }
  [[nodiscard]] std::optional<std::uint64_t>
  last_journal_sequence() const noexcept override;
  [[nodiscard]] std::optional<std::uint64_t>
  next_journal_sequence() const noexcept {
    return next_journal_sequence_;
  }
  [[nodiscard]] std::optional<std::uint64_t> active_segment_id() const noexcept;
  [[nodiscard]] std::string_view active_segment_path() const noexcept;
  [[nodiscard]] std::string_view guard_path() const noexcept;

  // These pointers remain valid for this committer's lifetime. The engine must
  // be mutated through apply_with_commit(..., *this) after startup.
  [[nodiscard]] LobEngine *engine() noexcept;
  [[nodiscard]] const LobEngine *engine() const noexcept;
  [[nodiscard]] protocol::StockDirectory *directory() noexcept;
  [[nodiscard]] const protocol::StockDirectory *directory() const noexcept;

private:
  friend class SegmentedArtifactCleanup;
  friend class SegmentedCatalogCompactor;
  friend class SegmentedReclamationExecutor;
  friend class SegmentedReclamationPlanner;

  [[nodiscard]] journal::JournalFileWriter *writer() noexcept;
  [[nodiscard]] const journal::JournalFileWriter *writer() const noexcept;
  [[nodiscard]] RestartedState *state() noexcept;
  [[nodiscard]] const RestartedState *state() const noexcept;

  SegmentedRuntimeHandoffResult handoff_;
  std::optional<std::uint64_t> next_journal_sequence_;
  std::optional<journal::JournalSegmentCatalogIdentity>
      prepared_catalog_identity_;
  std::optional<PersistenceManifest> published_manifest_;
  std::uint64_t committed_events_ = 0;
  JournalCommitterStatus status_ = JournalCommitterStatus::WriterUnavailable;
  SegmentedRotationPreparationStatus rotation_preparation_status_ =
      SegmentedRotationPreparationStatus::NotAttempted;
  SegmentedRotationPublicationStatus rotation_publication_status_ =
      SegmentedRotationPublicationStatus::NotAttempted;
};

} // namespace core
