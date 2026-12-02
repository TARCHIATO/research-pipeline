#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "core/SegmentedRestartAuthority.h"

namespace core {

class SegmentedRuntimeHandoff;
class SegmentedJournalEventCommitter;
class SegmentedArtifactCleanup;
class SegmentedCatalogCompactor;
class SegmentedReclamationExecutor;
class SegmentedReclamationPlanner;

class SegmentedActiveWriterOwnership final {
public:
  ~SegmentedActiveWriterOwnership();

  SegmentedActiveWriterOwnership(const SegmentedActiveWriterOwnership &) =
      delete;
  SegmentedActiveWriterOwnership &
  operator=(const SegmentedActiveWriterOwnership &) = delete;

  [[nodiscard]] journal::JournalFileWriter &writer() noexcept {
    return *writer_;
  }
  [[nodiscard]] const journal::JournalFileWriter &writer() const noexcept {
    return *writer_;
  }
  [[nodiscard]] bool has_writer() const noexcept {
    return writer_ != nullptr;
  }
  [[nodiscard]] std::uint64_t active_segment_id() const noexcept {
    return active_segment_id_;
  }
  [[nodiscard]] const std::string &active_segment_path() const noexcept {
    return active_segment_path_;
  }
  [[nodiscard]] const std::string &guard_path() const noexcept {
    return guard_path_;
  }

private:
  friend class SegmentedRuntimeHandoff;
  friend class SegmentedJournalEventCommitter;
  friend class SegmentedArtifactCleanup;
  friend class SegmentedCatalogCompactor;
  friend class SegmentedReclamationExecutor;
  friend class SegmentedReclamationPlanner;

  SegmentedActiveWriterOwnership(
      int guard_fd, std::unique_ptr<journal::JournalFileWriter> writer,
      std::uint64_t active_segment_id, std::string active_segment_path,
      std::string guard_path) noexcept;
  void close() noexcept;

  int guard_fd_ = -1;
  std::unique_ptr<journal::JournalFileWriter> writer_;
  std::uint64_t active_segment_id_ = 0;
  std::string active_segment_path_;
  std::string guard_path_;
};

enum class SegmentedRuntimeHandoffStatus : std::uint8_t {
  Ready,
  ConfigurationInvalid,
  OwnershipUnavailable,
  AuthorityFailed,
  WriterUnavailable,
  ContinuityMismatch,
};

struct SegmentedRuntimeHandoffResult final {
  SegmentedRuntimeHandoffStatus status =
      SegmentedRuntimeHandoffStatus::ConfigurationInvalid;
  SegmentedRestartAuthorityResult authority;
  std::unique_ptr<SegmentedActiveWriterOwnership> ownership;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == SegmentedRuntimeHandoffStatus::Ready && ownership &&
           authority;
  }
};

class SegmentedRuntimeHandoff final {
public:
  static constexpr const char *guard_suffix = ".ownership.lock";

  [[nodiscard]] static SegmentedRuntimeHandoffResult
  restore(std::span<const std::string> manifest_paths,
          std::span<const std::string> snapshot_paths,
          std::span<const std::string> catalog_paths,
          const std::string &journal_base_path,
          const CompleteSnapshotLimits &snapshot_limits,
          const journal::SegmentedJournalLimits &journal_limits = {},
          journal::JournalSyncMode sync_mode = journal::JournalSyncMode::Data);
};

} // namespace core
