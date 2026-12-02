#include "core/SegmentedCatalogCompaction.h"

#include <filesystem>
#include <limits>
#include <memory>
#include <utility>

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
    return absolute.lexically_normal().string();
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

bool snapshot_matches(const CompleteSnapshotIdentity &snapshot,
                      const PersistenceManifest &manifest) noexcept {
  return snapshot.journal_sequence == manifest.snapshot_journal_sequence &&
         snapshot.source && *snapshot.source == manifest.source &&
         snapshot.artifact_digest == manifest.snapshot_artifact_digest;
}

} // namespace

SegmentedCatalogCompactionResult SegmentedCatalogCompactor::compact(
    SegmentedJournalEventCommitter &committer, const std::string &snapshot_path,
    const std::string &catalog_path, const std::string &manifest_path,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits,
    std::size_t retention_count, journal::JournalSyncMode sync_mode,
    IPersistenceBoundaryObserver *boundary_observer) noexcept {
  SegmentedCatalogCompactionResult result;
  try {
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
      result.status = SegmentedCatalogCompactionStatus::CommitterUnavailable;
      return result;
    }
    result.previous_segment_count = selected->catalog.segments.size();
    if (result.previous_segment_count <= 2) {
      result.status = SegmentedCatalogCompactionStatus::NotNeeded;
      return result;
    }
    if (retention_count < 2 ||
        retention_count >
            journal::JournalSegmentCatalogFile::maximum_retention_count ||
        snapshot_limits.active_order_capacity == 0 ||
        selected->catalog.generation ==
            std::numeric_limits<std::uint64_t>::max() ||
        !same_path(snapshot_path,
                   committer.handoff_.authority.selected_snapshot_path) ||
        !same_path(catalog_path,
                   committer.handoff_.authority.selected_catalog_path) ||
        !same_path(manifest_path,
                   committer.handoff_.authority.selected_manifest_path)) {
      result.status = SegmentedCatalogCompactionStatus::ConfigurationInvalid;
      return result;
    }

    const bool distinct_paths = !same_path(snapshot_path, catalog_path) &&
                                !same_path(snapshot_path, manifest_path) &&
                                !same_path(catalog_path, manifest_path);
    const auto expected_active = journal::JournalSegmentLayout::path(
        journal_base_path, owner->active_segment_id_);
    if (!distinct_paths || !expected_active ||
        *expected_active != owner->active_segment_path_ ||
        same_path(snapshot_path, owner->guard_path_) ||
        same_path(catalog_path, owner->guard_path_) ||
        same_path(manifest_path, owner->guard_path_)) {
      result.status = SegmentedCatalogCompactionStatus::ConfigurationInvalid;
      return result;
    }
    for (const auto &segment : selected->catalog.segments) {
      const auto path = journal::JournalSegmentLayout::path(journal_base_path,
                                                            segment.segment_id);
      if (!path || same_path(snapshot_path, *path) ||
          same_path(catalog_path, *path) || same_path(manifest_path, *path)) {
        result.status = SegmentedCatalogCompactionStatus::ConfigurationInvalid;
        return result;
      }
    }

    const auto manifest = PersistenceManifestFile::restore(manifest_path);
    const auto catalog = journal::JournalSegmentCatalogFile::restore_identity(
        catalog_path, journal_limits.catalog);
    const auto snapshot =
        CompleteSnapshotFile::inspect_identity(snapshot_path, snapshot_limits);
    if (!manifest || !manifest->segment_catalog || !catalog ||
        *catalog != *selected || !snapshot ||
        !snapshot_matches(*snapshot, *manifest) ||
        !manifest_authorizes_segment_catalog(*manifest, *catalog)) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status = SegmentedCatalogCompactionStatus::AuthorityMismatch;
      return result;
    }

    const auto &segments = selected->catalog.segments;
    const auto &checkpoint = segments[segments.size() - 2];
    const auto &active = segments.back();
    if (checkpoint.state != journal::JournalSegmentState::Sealed ||
        !checkpoint.last_journal_sequence || !checkpoint.source ||
        checkpoint.segment_id !=
            manifest->segment_catalog->checkpoint_segment_id ||
        *checkpoint.last_journal_sequence !=
            manifest->snapshot_journal_sequence ||
        active.state != journal::JournalSegmentState::Active ||
        active.segment_id != owner->active_segment_id_ ||
        active.event_count != 0 || active.committed_bytes != 0 ||
        active.previous_segment_digest != checkpoint.content_digest) {
      result.status = SegmentedCatalogCompactionStatus::AuthorityMismatch;
      return result;
    }
    const auto active_segment_id = active.segment_id;

    journal::JournalSegmentCatalog compacted{selected->catalog.generation + 1,
                                             {checkpoint, active}};
    const auto compacted_digest =
        journal::JournalSegmentCatalogCodec::artifact_digest(
            compacted, journal_limits.catalog);
    if (!compacted_digest) {
      result.status = SegmentedCatalogCompactionStatus::ConfigurationInvalid;
      return result;
    }
    journal::JournalSegmentCatalogIdentity compacted_identity{
        std::move(compacted), *compacted_digest};
    auto compacted_manifest = *manifest;
    compacted_manifest.segment_catalog = SegmentCatalogBinding{
        compacted_identity.catalog.generation, checkpoint.segment_id,
        compacted_identity.artifact_digest};
    if (!manifest_authorizes_segment_catalog(compacted_manifest,
                                             compacted_identity)) {
      result.status = SegmentedCatalogCompactionStatus::ConfigurationInvalid;
      return result;
    }

    if (!journal::JournalSegmentCatalogFile::write(
            catalog_path, compacted_identity.catalog, retention_count,
            boundary_observer, journal_limits.catalog)) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status = SegmentedCatalogCompactionStatus::CatalogPublishFailed;
      return result;
    }
    const auto restored_catalog =
        journal::JournalSegmentCatalogFile::restore_identity(
            catalog_path, journal_limits.catalog);
    if (!restored_catalog || *restored_catalog != compacted_identity) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedCatalogCompactionStatus::CatalogVerificationFailed;
      return result;
    }

    if (!PersistenceManifestFile::write(manifest_path, compacted_manifest,
                                        retention_count, boundary_observer)) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status = SegmentedCatalogCompactionStatus::ManifestPublishFailed;
      return result;
    }
    const auto restored_manifest =
        PersistenceManifestFile::restore(manifest_path);
    if (!restored_manifest || *restored_manifest != compacted_manifest ||
        !manifest_authorizes_segment_catalog(*restored_manifest,
                                             compacted_identity)) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedCatalogCompactionStatus::ManifestVerificationFailed;
      return result;
    }

    const auto current_digest = committer.engine()->state_digest();
    const auto current_sequence = live_state->last_journal_sequence;
    const auto current_source = live_state->source;
    const auto active_path = owner->active_segment_path_;
    bool restartable = false;
    bool writer_reopened = false;
    owner->writer_.reset();
    const auto verify_and_reopen = [&]() noexcept {
      try {
        const auto verified = TransactionalRestart::restore_segmented(
            snapshot_path, compacted_manifest, compacted_identity,
            journal_base_path, snapshot_limits, journal_limits);
        restartable =
            current_digest && verified && verified.state &&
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
      result.status =
          SegmentedCatalogCompactionStatus::ActiveWriterReopenFailed;
      return result;
    }
    if (!restartable) {
      committer.status_ = JournalCommitterStatus::Failed;
      result.status =
          SegmentedCatalogCompactionStatus::AuthorityVerificationFailed;
      return result;
    }

    committer.handoff_.authority.selected_catalog_identity = compacted_identity;
    committer.handoff_.authority.selected_catalog_path = catalog_path;
    committer.handoff_.authority.selected_manifest_path = manifest_path;
    committer.handoff_.authority.selected_snapshot_path = snapshot_path;
    committer.handoff_.authority.selected_active_segment_id = active_segment_id;
    committer.handoff_.authority.selected_checkpoint_sequence =
        compacted_manifest.snapshot_journal_sequence;
    committer.published_manifest_ = compacted_manifest;
    result.status = SegmentedCatalogCompactionStatus::Compacted;
    result.compacted_segment_count = compacted_identity.catalog.segments.size();
    result.compacted_catalog = compacted_identity;
    result.published_manifest = compacted_manifest;
    return result;
  } catch (...) {
    committer.status_ = JournalCommitterStatus::Failed;
    result.status =
        SegmentedCatalogCompactionStatus::AuthorityVerificationFailed;
    return result;
  }
}

} // namespace core
