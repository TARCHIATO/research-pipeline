#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "core/CompleteSnapshot.h"
#include "core/JournalFile.h"
#include "core/PersistenceManifest.h"
#include "core/SegmentedJournal.h"
#include "lob/domain/Result.h"

namespace core {

enum class RestartStatus : std::uint8_t {
  Restored,
  SnapshotInvalid,
  JournalInvalid,
  CutoverMismatch,
  SourceMismatch,
  ManifestMismatch,
  DirectoryMismatch,
  ApplyRejected,
  FinalValidationFailed,
  ConfigurationInvalid,
};

struct RestartedState final {
  std::unique_ptr<LobEngine> engine;
  std::unique_ptr<protocol::StockDirectory> directory;
  std::uint64_t snapshot_journal_sequence = 0;
  std::uint64_t last_journal_sequence = 0;
  std::uint64_t journal_events_skipped = 0;
  std::uint64_t journal_events_applied = 0;
  std::uint64_t journal_events_ignored = 0;
  StateDigest state_digest{};
  std::optional<lob::domain::SourceIdentity> source;
};

struct TransactionalRestartResult final {
  RestartStatus status = RestartStatus::SnapshotInvalid;
  std::optional<RestartedState> state;
  journal::JournalScanResult journal_scan{};
  std::optional<journal::SegmentedJournalScanResult> segmented_journal_scan;
  std::optional<std::uint64_t> failed_journal_sequence;
  lob::domain::ErrorCode transition_error = lob::domain::ErrorCode::None;

  [[nodiscard]] explicit operator bool() const noexcept {
    return status == RestartStatus::Restored && state.has_value();
  }
};

class TransactionalRestart final {
public:
  [[nodiscard]] static TransactionalRestartResult
  restore(const std::string &snapshot_path, const std::string &journal_path,
          const CompleteSnapshotLimits &snapshot_limits,
          const journal::JournalFileLimits &journal_limits = {},
          const PersistenceManifest *manifest = nullptr);

  // Isolated format-2 composition boundary. Runtime rotation remains disabled
  // until writer sealing and publication ordering are integrated.
  [[nodiscard]] static TransactionalRestartResult restore_segmented(
      const std::string &snapshot_path, const PersistenceManifest &manifest,
      const journal::JournalSegmentCatalogIdentity &catalog_identity,
      const std::string &journal_base_path,
      const CompleteSnapshotLimits &snapshot_limits,
      const journal::SegmentedJournalLimits &journal_limits = {});

  // Reconstruct from a complete journal beginning at the declared first
  // global sequence. This covers a crash before the first valid snapshot.
  [[nodiscard]] static TransactionalRestartResult
  restore_journal(const std::string &journal_path,
                  const CompleteSnapshotLimits &state_limits,
                  std::uint64_t required_first_journal_sequence = 0,
                  const journal::JournalFileLimits &journal_limits = {});
};

} // namespace core
