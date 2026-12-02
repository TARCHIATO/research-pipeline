#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "core/CompleteSnapshot.h"
#include "core/JournalSegmentCatalog.h"
#include "core/PersistenceManifest.h"
#include "core/SegmentedJournal.h"

namespace core {

class SegmentedJournalEventCommitter;

enum class SegmentedCatalogCompactionStatus : std::uint8_t {
  Compacted,
  NotNeeded,
  CommitterUnavailable,
  ConfigurationInvalid,
  AuthorityMismatch,
  CatalogPublishFailed,
  CatalogVerificationFailed,
  ManifestPublishFailed,
  ManifestVerificationFailed,
  AuthorityVerificationFailed,
  ActiveWriterReopenFailed,
};

struct SegmentedCatalogCompactionResult final {
  SegmentedCatalogCompactionStatus status =
      SegmentedCatalogCompactionStatus::ConfigurationInvalid;
  std::size_t previous_segment_count = 0;
  std::size_t compacted_segment_count = 0;
  std::optional<journal::JournalSegmentCatalogIdentity> compacted_catalog;
  std::optional<PersistenceManifest> published_manifest;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedCatalogCompactionStatus::Compacted;
  }
};

// Publishes a catalog rooted at the snapshot checkpoint and switches authority
// with a binding manifest. Historical segment files are never deleted here.
class SegmentedCatalogCompactor final {
public:
  [[nodiscard]] static SegmentedCatalogCompactionResult
  compact(SegmentedJournalEventCommitter &committer,
          const std::string &snapshot_path, const std::string &catalog_path,
          const std::string &manifest_path,
          const std::string &journal_base_path,
          const CompleteSnapshotLimits &snapshot_limits,
          const journal::SegmentedJournalLimits &journal_limits = {},
          std::size_t retention_count = 2,
          journal::JournalSyncMode sync_mode = journal::JournalSyncMode::Data,
          IPersistenceBoundaryObserver *boundary_observer = nullptr) noexcept;
};

} // namespace core
