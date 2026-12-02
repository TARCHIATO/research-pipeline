#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "core/CompleteSnapshot.h"
#include "core/NormalizedEventCommitter.h"
#include "core/TransactionalRestart.h"

namespace core {

enum class PortableStartupStatus : std::uint8_t {
  ReadyFresh,
  ReadyFromJournal,
  ReadyFromSnapshotAndJournal,
  ExistingArtifactsRefused,
  IncompleteArtifactSet,
  RestartFailed,
  SequenceExhausted,
  CommitterUnavailable,
  ManifestInvalid,
  ConfigurationInvalid,
};

struct PortablePersistenceConfig final {
  std::string snapshot_path;
  std::string journal_path;
  bool resume_state = true;
  std::size_t order_capacity = 1'000'000;
  CompleteSnapshotLimits state_limits{};
  journal::JournalFileLimits journal_limits{};
  journal::JournalSyncMode sync_mode = journal::JournalSyncMode::Data;
  bool repair_incomplete_tail = true;
};

class PortableRuntimeState final {
public:
  PortableRuntimeState(std::unique_ptr<LobEngine> engine,
                       std::unique_ptr<protocol::StockDirectory> directory,
                       std::unique_ptr<JournalEventCommitter> committer,
                       std::optional<std::uint64_t> baseline_journal_sequence,
                       std::string snapshot_path, std::string journal_path,
                       std::string manifest_path, bool restored_from_backup,
                       bool recovered_incomplete_tail);

  PortableRuntimeState(const PortableRuntimeState &) = delete;
  PortableRuntimeState &operator=(const PortableRuntimeState &) = delete;

  [[nodiscard]] LobEngine &engine() noexcept { return *engine_; }
  [[nodiscard]] const LobEngine &engine() const noexcept { return *engine_; }
  [[nodiscard]] protocol::StockDirectory &directory() noexcept {
    return *directory_;
  }
  [[nodiscard]] const protocol::StockDirectory &directory() const noexcept {
    return *directory_;
  }
  [[nodiscard]] JournalEventCommitter &committer() noexcept {
    return *committer_;
  }
  [[nodiscard]] const JournalEventCommitter &committer() const noexcept {
    return *committer_;
  }
  [[nodiscard]] std::optional<std::uint64_t>
  current_journal_sequence() const noexcept;
  [[nodiscard]] bool checkpoint(std::size_t retention_count) const;
  [[nodiscard]] bool checkpoint(const LobEngine &engine,
                                const protocol::StockDirectory &directory,
                                std::size_t retention_count) const;
  [[nodiscard]] bool restored_from_backup() const noexcept {
    return restored_from_backup_;
  }
  [[nodiscard]] bool recovered_incomplete_tail() const noexcept {
    return recovered_incomplete_tail_;
  }

private:
  std::unique_ptr<LobEngine> engine_;
  std::unique_ptr<protocol::StockDirectory> directory_;
  std::unique_ptr<JournalEventCommitter> committer_;
  std::optional<std::uint64_t> baseline_journal_sequence_;
  std::string snapshot_path_;
  std::string journal_path_;
  std::string manifest_path_;
  bool restored_from_backup_ = false;
  bool recovered_incomplete_tail_ = false;
};

struct PortableStartupResult final {
  PortableStartupStatus status = PortableStartupStatus::ConfigurationInvalid;
  std::unique_ptr<PortableRuntimeState> state;
  RestartStatus restart_status = RestartStatus::ConfigurationInvalid;
  JournalCommitterStatus committer_status =
      JournalCommitterStatus::WriterUnavailable;

  [[nodiscard]] explicit operator bool() const noexcept {
    return state != nullptr &&
           (status == PortableStartupStatus::ReadyFresh ||
            status == PortableStartupStatus::ReadyFromJournal ||
            status == PortableStartupStatus::ReadyFromSnapshotAndJournal);
  }
};

class PortableRuntimePersistence final {
public:
  [[nodiscard]] static PortableStartupResult
  start(const PortablePersistenceConfig &config);
};

} // namespace core
