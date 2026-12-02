#include "core/SegmentedEventCommitter.h"

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core {
namespace {

bool prepare_durable_empty_file(const std::string &path) noexcept {
  try {
#ifndef _WIN32
    int flags = O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = ::open(path.c_str(), flags, 0644);
    if (fd < 0 && errno == EEXIST) {
      flags &= ~(O_CREAT | O_EXCL);
      fd = ::open(path.c_str(), flags);
    }
    struct stat state {};
    if (fd < 0 || ::fstat(fd, &state) != 0 || !S_ISREG(state.st_mode) ||
        state.st_size != 0 || ::flock(fd, LOCK_EX | LOCK_NB) != 0) {
      if (fd >= 0) (void)::close(fd);
      return false;
    }
    const bool file_synced = ::fsync(fd) == 0;
    (void)::flock(fd, LOCK_UN);
    const bool file_closed = ::close(fd) == 0;
    if (!file_synced || !file_closed) return false;

    const auto parent = std::filesystem::path(path).parent_path();
    const std::string directory = parent.empty() ? "." : parent.string();
    const int directory_fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
    if (directory_fd < 0) return false;
    const bool directory_synced = ::fsync(directory_fd) == 0;
    const bool directory_closed = ::close(directory_fd) == 0;
    return directory_synced && directory_closed;
#else
    std::error_code error;
    if (std::filesystem::exists(path, error)) {
      return !error && std::filesystem::is_regular_file(path, error) &&
             !error && std::filesystem::file_size(path, error) == 0 && !error;
    }
    if (error) return false;
    std::ofstream created(path, std::ios::binary | std::ios::out);
    created.flush();
    return static_cast<bool>(created);
#endif
  } catch (...) {
    return false;
  }
}

} // namespace

SegmentedJournalEventCommitter::SegmentedJournalEventCommitter(
    SegmentedRuntimeHandoffResult &&handoff)
    : handoff_(std::move(handoff)) {
  if (!handoff_)
    return;

  const auto *restored = state();
  const auto *active_writer = writer();
  if (restored == nullptr || active_writer == nullptr ||
      !active_writer->is_open())
    return;

  const auto writer_last = active_writer->last_journal_sequence();
  if (writer_last) {
    if (*writer_last != restored->last_journal_sequence) {
      status_ = JournalCommitterStatus::SequenceMismatch;
      return;
    }
  } else if (!handoff_.authority.selected_checkpoint_sequence ||
             *handoff_.authority.selected_checkpoint_sequence !=
                 restored->last_journal_sequence) {
    status_ = JournalCommitterStatus::SequenceMismatch;
    return;
  }

  if (restored->last_journal_sequence ==
      std::numeric_limits<std::uint64_t>::max()) {
    status_ = JournalCommitterStatus::SequenceExhausted;
    return;
  }
  next_journal_sequence_ = restored->last_journal_sequence + 1;
  status_ = JournalCommitterStatus::Ready;
}

bool SegmentedJournalEventCommitter::ready() const noexcept {
  const auto *active_writer = writer();
  return active_writer != nullptr && active_writer->is_open() &&
         status_ == JournalCommitterStatus::Ready &&
         next_journal_sequence_.has_value();
}

bool SegmentedJournalEventCommitter::commit(
    const lob::domain::NormalizedEvent &event) noexcept {
  if (!ready())
    return false;
  try {
    const auto events =
        std::span<const lob::domain::NormalizedEvent>{&event, 1};
    if (!writer()->append(events, *next_journal_sequence_)) {
      status_ = JournalCommitterStatus::Failed;
      return false;
    }
    if (auto *restored = state())
      restored->last_journal_sequence = *next_journal_sequence_;
    ++committed_events_;
    if (*next_journal_sequence_ ==
        std::numeric_limits<std::uint64_t>::max()) {
      next_journal_sequence_.reset();
      status_ = JournalCommitterStatus::SequenceExhausted;
    } else {
      ++*next_journal_sequence_;
    }
    return true;
  } catch (...) {
    status_ = JournalCommitterStatus::Failed;
    return false;
  }
}

bool SegmentedJournalEventCommitter::prepare_rotation(
    const std::string &journal_base_path,
    const journal::SegmentedJournalLimits &limits,
    journal::JournalSyncMode sync_mode) noexcept {
  bool writer_released = false;
  try {
    if (!ready()) {
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::CommitterUnavailable;
      return false;
    }
    auto *owner = handoff_.ownership.get();
    const auto current_id = owner->active_segment_id_;
    const auto current_path =
        journal::JournalSegmentLayout::path(journal_base_path, current_id);
    if (!current_path || *current_path != owner->active_segment_path_ ||
        current_id == std::numeric_limits<std::uint64_t>::max()) {
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::ConfigurationInvalid;
      return false;
    }
    const auto *selected = handoff_.authority.selected_catalog_identity
                               ? &*handoff_.authority.selected_catalog_identity
                               : nullptr;
    if (selected == nullptr || selected->catalog.segments.empty() ||
        selected->catalog.generation ==
            std::numeric_limits<std::uint64_t>::max() ||
        selected->catalog.segments.size() >= limits.catalog.maximum_segments ||
        selected->catalog.segments.back().segment_id != current_id ||
        selected->catalog.segments.back().state !=
            journal::JournalSegmentState::Active) {
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::CatalogMismatch;
      return false;
    }
    if (owner->writer_->committed_bytes() == 0) {
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::ActiveSegmentEmpty;
      return false;
    }
    const auto captured_bytes = owner->writer_->committed_bytes();
    const auto captured_last = owner->writer_->last_journal_sequence();
    if (!captured_last || !next_journal_sequence_ ||
        *next_journal_sequence_ == 0 ||
        *captured_last != *next_journal_sequence_ - 1) {
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::ActiveSegmentInvalid;
      return false;
    }

    const auto successor_id = current_id + 1;
    const auto successor_path =
        journal::JournalSegmentLayout::path(journal_base_path, successor_id);
    if (!successor_path) {
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::ConfigurationInvalid;
      return false;
    }
    auto proposed = selected->catalog;
    proposed.segments.reserve(proposed.segments.size() + 1);

    owner->writer_.reset();
    writer_released = true;
    const auto scan = journal::JournalFileScanner::scan(*current_path,
                                                        limits.file);
    const auto *restored = state();
    if (scan.status != journal::JournalScanStatus::Complete ||
        scan.committed_bytes != captured_bytes || scan.event_count == 0 ||
        scan.last_journal_sequence != captured_last || !scan.source ||
        restored == nullptr || !restored->source ||
        *scan.source != *restored->source) {
      status_ = JournalCommitterStatus::Failed;
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::ActiveSegmentInvalid;
      return false;
    }

    auto &sealed = proposed.segments.back();
    sealed.state = journal::JournalSegmentState::Sealed;
    sealed.committed_bytes = scan.committed_bytes;
    sealed.event_count = scan.event_count;
    sealed.first_journal_sequence = scan.first_journal_sequence;
    sealed.last_journal_sequence = scan.last_journal_sequence;
    sealed.source = scan.source;
    sealed.content_digest = scan.committed_digest;
    lob::utils::Sha256 empty_digest;
    proposed.segments.push_back(journal::JournalSegmentDescriptor{
        successor_id, journal::JournalSegmentState::Active, 0, 0,
        std::nullopt, std::nullopt, std::nullopt, empty_digest.finish(),
        sealed.content_digest});
    ++proposed.generation;
    const auto artifact =
        journal::JournalSegmentCatalogCodec::artifact_digest(proposed,
                                                              limits.catalog);
    if (!artifact) {
      status_ = JournalCommitterStatus::Failed;
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::CatalogMismatch;
      return false;
    }
    if (!prepare_durable_empty_file(*successor_path)) {
      status_ = JournalCommitterStatus::Failed;
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::SuccessorUnavailable;
      return false;
    }
    auto successor = std::make_unique<journal::JournalFileWriter>(
        *successor_path, limits.file, sync_mode, false);
    if (!successor->is_open() || successor->committed_bytes() != 0 ||
        successor->last_journal_sequence()) {
      status_ = JournalCommitterStatus::Failed;
      rotation_preparation_status_ =
          SegmentedRotationPreparationStatus::SuccessorUnavailable;
      return false;
    }

    owner->writer_ = std::move(successor);
    owner->active_segment_id_ = successor_id;
    owner->active_segment_path_ = *successor_path;
    prepared_catalog_identity_ = journal::JournalSegmentCatalogIdentity{
        std::move(proposed), *artifact};
    status_ = JournalCommitterStatus::RotationPrepared;
    rotation_preparation_status_ =
        SegmentedRotationPreparationStatus::Prepared;
    return true;
  } catch (...) {
    if (writer_released) status_ = JournalCommitterStatus::Failed;
    rotation_preparation_status_ =
        SegmentedRotationPreparationStatus::ActiveSegmentInvalid;
    return false;
  }
}

bool SegmentedJournalEventCommitter::publish_prepared_rotation(
    const std::string &snapshot_path, const std::string &catalog_path,
    const std::string &manifest_path, const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits,
    std::size_t retention_count, journal::JournalSyncMode sync_mode,
    IPersistenceBoundaryObserver *boundary_observer) noexcept {
  try {
    if (status_ != JournalCommitterStatus::RotationPrepared ||
        !prepared_catalog_identity_ || !handoff_.ownership || !state() ||
        !engine() || !directory()) {
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::CommitterUnavailable;
      return false;
    }
    const auto &prepared = *prepared_catalog_identity_;
    const auto &segments = prepared.catalog.segments;
    auto *owner = handoff_.ownership.get();
    const bool distinct_paths = snapshot_path != catalog_path &&
                                snapshot_path != manifest_path &&
                                catalog_path != manifest_path;
    const auto expected_active_path = journal::JournalSegmentLayout::path(
        journal_base_path, owner->active_segment_id_);
    if (snapshot_path.empty() || catalog_path.empty() ||
        manifest_path.empty() || !distinct_paths || retention_count < 2 ||
        retention_count >
            journal::JournalSegmentCatalogFile::maximum_retention_count ||
        snapshot_limits.active_order_capacity == 0 || segments.size() < 2 ||
        !expected_active_path ||
        *expected_active_path != owner->active_segment_path_ ||
        snapshot_path == owner->active_segment_path_ ||
        catalog_path == owner->active_segment_path_ ||
        manifest_path == owner->active_segment_path_ ||
        snapshot_path == owner->guard_path_ ||
        catalog_path == owner->guard_path_ ||
        manifest_path == owner->guard_path_ ||
        !owner->writer_ || !owner->writer_->is_open() ||
        owner->writer_->committed_bytes() != 0 ||
        owner->writer_->last_journal_sequence()) {
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::ConfigurationInvalid;
      return false;
    }
    for (const auto &segment : segments) {
      const auto segment_path = journal::JournalSegmentLayout::path(
          journal_base_path, segment.segment_id);
      if (!segment_path || snapshot_path == *segment_path ||
          catalog_path == *segment_path || manifest_path == *segment_path) {
        rotation_publication_status_ =
            SegmentedRotationPublicationStatus::ConfigurationInvalid;
        return false;
      }
    }

    const auto &checkpoint = segments[segments.size() - 2];
    const auto &active = segments.back();
    const auto cut = next_journal_sequence_
                         ? std::optional<std::uint64_t>{
                               *next_journal_sequence_ - 1}
                         : std::nullopt;
    if (!cut || checkpoint.state != journal::JournalSegmentState::Sealed ||
        !checkpoint.last_journal_sequence || !checkpoint.source ||
        *checkpoint.last_journal_sequence != *cut ||
        checkpoint.committed_bytes == 0 || checkpoint.event_count == 0 ||
        active.state != journal::JournalSegmentState::Active ||
        active.segment_id != owner->active_segment_id_ ||
        active.event_count != 0 || active.committed_bytes != 0 ||
        active.previous_segment_digest != checkpoint.content_digest) {
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::ConfigurationInvalid;
      return false;
    }

    CompleteSnapshotIdentity snapshot_identity;
    if (!CompleteSnapshotFile::write(
            snapshot_path, *engine(), *directory(), *cut, retention_count,
            boundary_observer, &snapshot_identity)) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::SnapshotPublishFailed;
      return false;
    }
    const auto inspected =
        CompleteSnapshotFile::inspect_identity(snapshot_path, snapshot_limits);
    if (!inspected || inspected->journal_sequence != *cut ||
        inspected->state_digest != snapshot_identity.state_digest ||
        inspected->source != checkpoint.source ||
        inspected->artifact_digest != snapshot_identity.artifact_digest) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::SnapshotVerificationFailed;
      return false;
    }

    if (!journal::JournalSegmentCatalogFile::write(
            catalog_path, prepared.catalog, retention_count,
            boundary_observer, journal_limits.catalog)) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::CatalogPublishFailed;
      return false;
    }
    const auto restored_catalog =
        journal::JournalSegmentCatalogFile::restore_identity(
            catalog_path, journal_limits.catalog);
    if (!restored_catalog || *restored_catalog != prepared) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::CatalogVerificationFailed;
      return false;
    }

    const PersistenceManifest manifest{
        *cut,
        *next_journal_sequence_,
        checkpoint.committed_bytes,
        *checkpoint.source,
        snapshot_identity.artifact_digest,
        checkpoint.content_digest,
        SegmentCatalogBinding{prepared.catalog.generation,
                              checkpoint.segment_id,
                              prepared.artifact_digest}};
    if (!manifest_authorizes_segment_catalog(manifest, prepared) ||
        !PersistenceManifestFile::write(manifest_path, manifest,
                                        retention_count, boundary_observer)) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::ManifestPublishFailed;
      return false;
    }
    const auto restored_manifest =
        PersistenceManifestFile::restore(manifest_path);
    if (!restored_manifest || *restored_manifest != manifest ||
        !manifest_authorizes_segment_catalog(*restored_manifest, prepared)) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::AuthorityVerificationFailed;
      return false;
    }

    owner->writer_.reset();
    const auto verified = TransactionalRestart::restore_segmented(
        snapshot_path, manifest, prepared, journal_base_path, snapshot_limits,
        journal_limits);
    const auto current_digest = engine()->state_digest();
    if (!verified || !verified.state || !current_digest ||
        verified.state->last_journal_sequence != *cut ||
        verified.state->state_digest != *current_digest ||
        verified.state->source != checkpoint.source) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::AuthorityVerificationFailed;
      return false;
    }

    auto successor = std::make_unique<journal::JournalFileWriter>(
        owner->active_segment_path_, journal_limits.file, sync_mode, false);
    if (!successor->is_open() || successor->committed_bytes() != 0 ||
        successor->last_journal_sequence()) {
      status_ = JournalCommitterStatus::Failed;
      rotation_publication_status_ =
          SegmentedRotationPublicationStatus::SuccessorReopenFailed;
      return false;
    }
    owner->writer_ = std::move(successor);

    auto *restored_state = state();
    restored_state->snapshot_journal_sequence = *cut;
    restored_state->last_journal_sequence = *cut;
    restored_state->state_digest = *current_digest;
    handoff_.authority.selected_snapshot_path = snapshot_path;
    handoff_.authority.selected_catalog_path = catalog_path;
    handoff_.authority.selected_manifest_path = manifest_path;
    handoff_.authority.selected_catalog_identity = prepared;
    handoff_.authority.selected_active_segment_id = active.segment_id;
    handoff_.authority.selected_checkpoint_sequence = *cut;
    published_manifest_ = manifest;
    prepared_catalog_identity_.reset();
    status_ = JournalCommitterStatus::Ready;
    rotation_preparation_status_ =
        SegmentedRotationPreparationStatus::NotAttempted;
    rotation_publication_status_ =
        SegmentedRotationPublicationStatus::Published;
    return true;
  } catch (...) {
    status_ = JournalCommitterStatus::Failed;
    rotation_publication_status_ =
        SegmentedRotationPublicationStatus::AuthorityVerificationFailed;
    return false;
  }
}

std::optional<std::uint64_t>
SegmentedJournalEventCommitter::last_journal_sequence() const noexcept {
  const auto *active_writer = writer();
  return active_writer == nullptr ? std::nullopt
                                  : active_writer->last_journal_sequence();
}

std::optional<std::uint64_t>
SegmentedJournalEventCommitter::active_segment_id() const noexcept {
  return handoff_.ownership
             ? std::optional<std::uint64_t>{
                   handoff_.ownership->active_segment_id()}
             : std::nullopt;
}

std::string_view
SegmentedJournalEventCommitter::active_segment_path() const noexcept {
  return handoff_.ownership ? handoff_.ownership->active_segment_path()
                            : std::string_view{};
}

std::string_view SegmentedJournalEventCommitter::guard_path() const noexcept {
  return handoff_.ownership ? handoff_.ownership->guard_path()
                            : std::string_view{};
}

LobEngine *SegmentedJournalEventCommitter::engine() noexcept {
  auto *restored = state();
  return restored == nullptr ? nullptr : restored->engine.get();
}

const LobEngine *SegmentedJournalEventCommitter::engine() const noexcept {
  const auto *restored = state();
  return restored == nullptr ? nullptr : restored->engine.get();
}

protocol::StockDirectory *
SegmentedJournalEventCommitter::directory() noexcept {
  auto *restored = state();
  return restored == nullptr ? nullptr : restored->directory.get();
}

const protocol::StockDirectory *
SegmentedJournalEventCommitter::directory() const noexcept {
  const auto *restored = state();
  return restored == nullptr ? nullptr : restored->directory.get();
}

journal::JournalFileWriter *
SegmentedJournalEventCommitter::writer() noexcept {
  return handoff_.ownership && handoff_.ownership->has_writer()
             ? &handoff_.ownership->writer()
             : nullptr;
}

const journal::JournalFileWriter *
SegmentedJournalEventCommitter::writer() const noexcept {
  return handoff_.ownership && handoff_.ownership->has_writer()
             ? &handoff_.ownership->writer()
             : nullptr;
}

RestartedState *SegmentedJournalEventCommitter::state() noexcept {
  return handoff_.authority.restart.state
             ? &*handoff_.authority.restart.state
             : nullptr;
}

const RestartedState *SegmentedJournalEventCommitter::state() const noexcept {
  return handoff_.authority.restart.state
             ? &*handoff_.authority.restart.state
             : nullptr;
}

} // namespace core
