#include "core/SegmentedRestartAuthority.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace core {
namespace {

struct SnapshotCandidate final {
  std::string path;
  CompleteSnapshotIdentity identity;
};

struct CatalogCandidate final {
  std::string path;
  journal::JournalSegmentCatalogIdentity identity;
};

bool snapshot_matches(const CompleteSnapshotIdentity &snapshot,
                      const PersistenceManifest &manifest) noexcept {
  return snapshot.journal_sequence == manifest.snapshot_journal_sequence &&
         snapshot.source == manifest.source &&
         snapshot.artifact_digest == manifest.snapshot_artifact_digest;
}

} // namespace

SegmentedRestartAuthorityResult SegmentedRestartAuthority::restore(
    std::span<const std::string> manifest_paths,
    std::span<const std::string> snapshot_paths,
    std::span<const std::string> catalog_paths,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits) {
  SegmentedRestartAuthorityResult result;
  if (manifest_paths.empty() || snapshot_paths.empty() ||
      catalog_paths.empty() ||
      manifest_paths.size() > maximum_candidates ||
      snapshot_paths.size() > maximum_candidates ||
      catalog_paths.size() > maximum_candidates ||
      journal_base_path.empty() || snapshot_limits.active_order_capacity == 0) {
    return result;
  }

  std::vector<SnapshotCandidate> snapshots;
  snapshots.reserve(snapshot_paths.size());
  for (const auto &path : snapshot_paths) {
    if (path.empty()) continue;
    auto identity =
        CompleteSnapshotFile::inspect_identity(path, snapshot_limits);
    if (identity)
      snapshots.push_back(SnapshotCandidate{path, std::move(*identity)});
  }

  std::vector<CatalogCandidate> catalogs;
  catalogs.reserve(catalog_paths.size());
  for (const auto &path : catalog_paths) {
    if (path.empty()) continue;
    auto identity = journal::JournalSegmentCatalogFile::restore_identity(
        path, journal_limits.catalog);
    if (identity)
      catalogs.push_back(CatalogCandidate{path, std::move(*identity)});
  }

  bool usable_manifest = false;
  std::optional<SegmentedRestartAuthorityResult> first_failure;
  std::uint64_t attempts = 0;
  for (const auto &manifest_path : manifest_paths) {
    if (manifest_path.empty()) continue;
    const auto manifest = PersistenceManifestFile::restore(manifest_path);
    if (!manifest || !manifest->segment_catalog) continue;
    usable_manifest = true;

    const auto catalog = std::find_if(
        catalogs.begin(), catalogs.end(), [&](const auto &candidate) {
          return manifest_authorizes_segment_catalog(*manifest,
                                                     candidate.identity);
        });
    if (catalog == catalogs.end()) continue;
    const auto snapshot = std::find_if(
        snapshots.begin(), snapshots.end(), [&](const auto &candidate) {
          return snapshot_matches(candidate.identity, *manifest);
        });
    if (snapshot == snapshots.end()) continue;

    ++attempts;
    auto restored = TransactionalRestart::restore_segmented(
        snapshot->path, *manifest, catalog->identity, journal_base_path,
        snapshot_limits, journal_limits);
    if (restored) {
      result.status = SegmentedRestartAuthorityStatus::Restored;
      result.restart = std::move(restored);
      result.selected_manifest_path = manifest_path;
      result.selected_snapshot_path = snapshot->path;
      result.selected_catalog_path = catalog->path;
      result.selected_catalog_identity = catalog->identity;
      result.selected_active_segment_id =
          catalog->identity.catalog.segments.back().segment_id;
      result.selected_checkpoint_sequence =
          manifest->snapshot_journal_sequence;
      result.attempted_authorities = attempts;
      return result;
    }
    if (!first_failure) {
      SegmentedRestartAuthorityResult failure;
      failure.status = SegmentedRestartAuthorityStatus::RestartFailed;
      failure.restart = std::move(restored);
      failure.selected_manifest_path = manifest_path;
      failure.selected_snapshot_path = snapshot->path;
      failure.selected_catalog_path = catalog->path;
      failure.selected_catalog_identity = catalog->identity;
      failure.selected_active_segment_id =
          catalog->identity.catalog.segments.back().segment_id;
      failure.selected_checkpoint_sequence =
          manifest->snapshot_journal_sequence;
      first_failure = std::move(failure);
    }
  }

  if (first_failure) {
    first_failure->attempted_authorities = attempts;
    return std::move(*first_failure);
  }
  result.status = usable_manifest
                      ? SegmentedRestartAuthorityStatus::NoCoherentArtifactSet
                      : SegmentedRestartAuthorityStatus::NoUsableManifest;
  return result;
}

} // namespace core
