#include "core/SegmentCatalogAuthority.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <utility>

namespace core {
namespace {

bool all_zero(const lob::utils::Sha256::Digest& value) noexcept {
    return std::all_of(value.begin(), value.end(),
                       [](std::uint8_t byte) { return byte == 0; });
}

bool valid_segmented_manifest(const PersistenceManifest& manifest) noexcept {
    return manifest.segment_catalog &&
           manifest.snapshot_journal_sequence !=
               std::numeric_limits<std::uint64_t>::max() &&
           manifest.next_journal_sequence ==
               manifest.snapshot_journal_sequence + 1 &&
           manifest.journal_committed_bytes != 0 &&
           !all_zero(manifest.snapshot_artifact_digest) &&
           !all_zero(manifest.journal_prefix_digest) &&
           !all_zero(manifest.segment_catalog->artifact_digest);
}

}  // namespace

bool manifest_authorizes_segment_catalog(
    const PersistenceManifest& manifest,
    const journal::JournalSegmentCatalogIdentity& identity) noexcept {
    if (!valid_segmented_manifest(manifest) ||
        manifest.segment_catalog->generation != identity.catalog.generation ||
        manifest.segment_catalog->artifact_digest != identity.artifact_digest) {
        return false;
    }
    const auto checkpoint = std::find_if(
        identity.catalog.segments.begin(), identity.catalog.segments.end(),
        [&](const auto& segment) {
            return segment.segment_id ==
                   manifest.segment_catalog->checkpoint_segment_id;
        });
    if (checkpoint == identity.catalog.segments.end() ||
        checkpoint->event_count == 0 || !checkpoint->last_journal_sequence ||
        !checkpoint->source ||
        *checkpoint->last_journal_sequence !=
            manifest.snapshot_journal_sequence ||
        checkpoint->committed_bytes != manifest.journal_committed_bytes ||
        *checkpoint->source != manifest.source ||
        checkpoint->content_digest != manifest.journal_prefix_digest) {
        return false;
    }
    return std::none_of(
        std::next(checkpoint), identity.catalog.segments.end(),
        [](const auto& segment) { return segment.event_count != 0; });
}

std::optional<AuthorizedSegmentCatalog> SegmentCatalogAuthority::select(
    const PersistenceManifest& manifest,
    std::span<const std::string> candidate_paths,
    const journal::JournalSegmentCatalogLimits& limits) {
    if (!valid_segmented_manifest(manifest) || candidate_paths.empty() ||
        candidate_paths.size() > maximum_candidates) {
        return std::nullopt;
    }
    for (const auto& path : candidate_paths) {
        if (path.empty()) continue;
        auto identity =
            journal::JournalSegmentCatalogFile::restore_identity(path, limits);
        if (identity && manifest_authorizes_segment_catalog(manifest, *identity)) {
            return AuthorizedSegmentCatalog{path, std::move(*identity)};
        }
    }
    return std::nullopt;
}

}  // namespace core
