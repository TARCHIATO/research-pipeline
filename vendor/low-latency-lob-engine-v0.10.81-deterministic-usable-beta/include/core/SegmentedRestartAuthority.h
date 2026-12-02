#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "core/SegmentCatalogAuthority.h"
#include "core/TransactionalRestart.h"

namespace core {

enum class SegmentedRestartAuthorityStatus : std::uint8_t {
  Restored,
  ConfigurationInvalid,
  NoUsableManifest,
  NoCoherentArtifactSet,
  RestartFailed,
};

struct SegmentedRestartAuthorityResult final {
  SegmentedRestartAuthorityStatus status =
      SegmentedRestartAuthorityStatus::ConfigurationInvalid;
  TransactionalRestartResult restart;
  std::string selected_manifest_path;
  std::string selected_snapshot_path;
  std::string selected_catalog_path;
  std::optional<journal::JournalSegmentCatalogIdentity>
      selected_catalog_identity;
  std::optional<std::uint64_t> selected_active_segment_id;
  std::optional<std::uint64_t> selected_checkpoint_sequence;
  std::uint64_t attempted_authorities = 0;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedRestartAuthorityStatus::Restored && restart;
  }
};

class SegmentedRestartAuthority final {
public:
  static constexpr std::size_t maximum_candidates =
      journal::JournalSegmentCatalogFile::maximum_retention_count + 1;

  // Every candidate list is ordered by caller policy, conventionally primary
  // then retained generations. Only one exact manifest/snapshot/catalog
  // authority is attempted at a time, and the first successful one wins.
  [[nodiscard]] static SegmentedRestartAuthorityResult restore(
      std::span<const std::string> manifest_paths,
      std::span<const std::string> snapshot_paths,
      std::span<const std::string> catalog_paths,
      const std::string &journal_base_path,
      const CompleteSnapshotLimits &snapshot_limits,
      const journal::SegmentedJournalLimits &journal_limits = {});
};

} // namespace core
