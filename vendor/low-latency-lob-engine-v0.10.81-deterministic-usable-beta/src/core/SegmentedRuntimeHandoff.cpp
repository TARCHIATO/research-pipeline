#include "core/SegmentedRuntimeHandoff.h"

#include <filesystem>
#include <optional>
#include <utility>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace core {
namespace {

std::optional<std::string> ownership_guard_path(
    const std::string &base_path) {
  const std::string suffix = SegmentedRuntimeHandoff::guard_suffix;
  if (base_path.empty() || base_path.find('\0') != std::string::npos ||
      base_path.size() > journal::JournalSegmentLayout::maximum_path_bytes -
                             suffix.size()) {
    return std::nullopt;
  }
  return base_path + suffix;
}

class OwnershipGuard final {
public:
  explicit OwnershipGuard(const std::string &path) noexcept {
#ifndef _WIN32
    int flags = O_RDWR | O_CREAT | O_CLOEXEC | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    fd_ = ::open(path.c_str(), flags, 0644);
    struct stat state {};
    if (fd_ < 0 || ::fstat(fd_, &state) != 0 || !S_ISREG(state.st_mode) ||
        ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
      close();
    }
#else
    (void)path;
#endif
  }

  ~OwnershipGuard() { close(); }
  OwnershipGuard(const OwnershipGuard &) = delete;
  OwnershipGuard &operator=(const OwnershipGuard &) = delete;

  [[nodiscard]] bool acquired() const noexcept { return fd_ >= 0; }
  [[nodiscard]] int release() noexcept {
    const int released = fd_;
    fd_ = -1;
    return released;
  }

private:
  void close() noexcept {
#ifndef _WIN32
    if (fd_ >= 0) {
      (void)::flock(fd_, LOCK_UN);
      (void)::close(fd_);
      fd_ = -1;
    }
#endif
  }

  int fd_ = -1;
};

} // namespace

SegmentedActiveWriterOwnership::SegmentedActiveWriterOwnership(
    int guard_fd, std::unique_ptr<journal::JournalFileWriter> writer,
    std::uint64_t active_segment_id, std::string active_segment_path,
    std::string guard_path) noexcept
    : guard_fd_(guard_fd), writer_(std::move(writer)),
      active_segment_id_(active_segment_id),
      active_segment_path_(std::move(active_segment_path)),
      guard_path_(std::move(guard_path)) {}

SegmentedActiveWriterOwnership::~SegmentedActiveWriterOwnership() { close(); }

void SegmentedActiveWriterOwnership::close() noexcept {
  writer_.reset();
#ifndef _WIN32
  if (guard_fd_ >= 0) {
    (void)::flock(guard_fd_, LOCK_UN);
    (void)::close(guard_fd_);
    guard_fd_ = -1;
  }
#endif
}

SegmentedRuntimeHandoffResult SegmentedRuntimeHandoff::restore(
    std::span<const std::string> manifest_paths,
    std::span<const std::string> snapshot_paths,
    std::span<const std::string> catalog_paths,
    const std::string &journal_base_path,
    const CompleteSnapshotLimits &snapshot_limits,
    const journal::SegmentedJournalLimits &journal_limits,
    journal::JournalSyncMode sync_mode) {
  SegmentedRuntimeHandoffResult result;
  if (manifest_paths.empty() || snapshot_paths.empty() ||
      catalog_paths.empty() ||
      manifest_paths.size() > SegmentedRestartAuthority::maximum_candidates ||
      snapshot_paths.size() > SegmentedRestartAuthority::maximum_candidates ||
      catalog_paths.size() > SegmentedRestartAuthority::maximum_candidates ||
      snapshot_limits.active_order_capacity == 0) {
    return result;
  }
  const auto guard_path = ownership_guard_path(journal_base_path);
  if (!guard_path) return result;

  OwnershipGuard guard(*guard_path);
  if (!guard.acquired()) {
    result.status = SegmentedRuntimeHandoffStatus::OwnershipUnavailable;
    return result;
  }
  result.authority = SegmentedRestartAuthority::restore(
      manifest_paths, snapshot_paths, catalog_paths, journal_base_path,
      snapshot_limits, journal_limits);
  if (!result.authority) {
    result.status =
        result.authority.status ==
                SegmentedRestartAuthorityStatus::ConfigurationInvalid
            ? SegmentedRuntimeHandoffStatus::ConfigurationInvalid
            : SegmentedRuntimeHandoffStatus::AuthorityFailed;
    return result;
  }
  if (!result.authority.selected_active_segment_id ||
      !result.authority.selected_checkpoint_sequence ||
      !result.authority.restart.state) {
    result.status = SegmentedRuntimeHandoffStatus::ContinuityMismatch;
    return result;
  }

  const auto active_path = journal::JournalSegmentLayout::path(
      journal_base_path, *result.authority.selected_active_segment_id);
  if (!active_path) {
    result.status = SegmentedRuntimeHandoffStatus::ConfigurationInvalid;
    return result;
  }
  auto writer = std::make_unique<journal::JournalFileWriter>(
      *active_path, journal_limits.file, sync_mode, false);
  if (!writer->is_open()) {
    result.status = SegmentedRuntimeHandoffStatus::WriterUnavailable;
    return result;
  }

  const auto writer_last = writer->last_journal_sequence();
  const auto restored_last =
      result.authority.restart.state->last_journal_sequence;
  if ((writer_last && *writer_last != restored_last) ||
      (!writer_last && restored_last !=
                           *result.authority.selected_checkpoint_sequence)) {
    result.status = SegmentedRuntimeHandoffStatus::ContinuityMismatch;
    return result;
  }

  result.ownership.reset(new SegmentedActiveWriterOwnership(
      guard.release(), std::move(writer),
      *result.authority.selected_active_segment_id, *active_path,
      *guard_path));
  result.status = SegmentedRuntimeHandoffStatus::Ready;
  return result;
}

} // namespace core
