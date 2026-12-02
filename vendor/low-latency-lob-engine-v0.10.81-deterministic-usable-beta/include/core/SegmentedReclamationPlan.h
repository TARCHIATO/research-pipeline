#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/SegmentedJournal.h"

namespace core {

class SegmentedJournalEventCommitter;

enum class SegmentedReclamationPlanStatus : std::uint8_t {
  Planned,
  ConfigurationInvalid,
  CommitterUnavailable,
  PrimaryAuthorityMismatch,
  AmbiguousAuthorityArtifact,
  DirectoryScanFailed,
  UnsafeSegmentArtifact,
  ReferencedSegmentMissing,
  LimitExceeded,
};

enum class SegmentedReclamationDisposition : std::uint8_t {
  SelectedAuthority,
  RetainedAuthority,
  ConservativeCatalog,
  Reclaimable,
};

struct SegmentedReclamationRecord final {
  std::uint64_t segment_id = 0;
  std::string path;
  SegmentedReclamationDisposition disposition =
      SegmentedReclamationDisposition::Reclaimable;
  std::uint64_t observed_bytes = 0;
  std::uint64_t catalog_reference_count = 0;

  [[nodiscard]] friend bool
  operator==(const SegmentedReclamationRecord &,
             const SegmentedReclamationRecord &) = default;
};

struct SegmentedReclamationPlanResult final {
  SegmentedReclamationPlanStatus status =
      SegmentedReclamationPlanStatus::ConfigurationInvalid;
  std::vector<SegmentedReclamationRecord> segments;
  std::uint64_t observed_manifest_count = 0;
  std::uint64_t observed_catalog_count = 0;
  std::uint64_t selected_segment_count = 0;
  std::uint64_t retained_segment_count = 0;
  std::uint64_t conservative_segment_count = 0;
  std::uint64_t reclaimable_segment_count = 0;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedReclamationPlanStatus::Planned;
  }

  [[nodiscard]] friend bool
  operator==(const SegmentedReclamationPlanResult &,
             const SegmentedReclamationPlanResult &) = default;
};

// Produces an ephemeral dependency plan while the segmented topology guard is
// held. The result never authorizes deletion and must not be reused by a later
// mutating operation without complete revalidation.
class SegmentedReclamationPlanner final {
public:
  static constexpr std::size_t maximum_observed_segments = 1U << 16;

  [[nodiscard]] static SegmentedReclamationPlanResult
  plan(SegmentedJournalEventCommitter &committer,
       const std::string &catalog_primary_path,
       const std::string &manifest_primary_path,
       const std::string &journal_base_path,
       const journal::SegmentedJournalLimits &journal_limits = {}) noexcept;
};

} // namespace core
