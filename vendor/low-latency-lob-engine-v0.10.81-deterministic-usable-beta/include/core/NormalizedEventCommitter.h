#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "core/JournalFile.h"
#include "lob/domain/NormalizedEvent.h"

namespace core {

enum class JournalCommitterStatus : std::uint8_t {
  Ready,
  WriterUnavailable,
  SequenceMismatch,
  SequenceExhausted,
  RotationPrepared,
  Failed,
};

class INormalizedEventCommitter {
public:
  virtual ~INormalizedEventCommitter() = default;

  [[nodiscard]] virtual bool
  commit(const lob::domain::NormalizedEvent &event) noexcept = 0;

  // Optional observability seam. Implementations that own a durable journal
  // expose the sequence assigned to the most recently committed event;
  // non-journal committers can retain the default empty result.
  [[nodiscard]] virtual std::optional<std::uint64_t>
  last_journal_sequence() const noexcept {
    return std::nullopt;
  }
};

class JournalEventCommitter final : public INormalizedEventCommitter {
public:
  JournalEventCommitter(
      std::string path, std::uint64_t expected_next_journal_sequence,
      const journal::JournalFileLimits &limits = {},
      journal::JournalSyncMode sync_mode = journal::JournalSyncMode::Data,
      bool repair_incomplete_tail = true);

  [[nodiscard]] bool
  commit(const lob::domain::NormalizedEvent &event) noexcept override;

  [[nodiscard]] bool ready() const noexcept;
  [[nodiscard]] bool failed() const noexcept {
    return status_ == JournalCommitterStatus::Failed;
  }
  [[nodiscard]] JournalCommitterStatus status() const noexcept {
    return status_;
  }
  [[nodiscard]] bool recovered_incomplete_tail() const noexcept {
    return writer_.recovered_incomplete_tail();
  }
  [[nodiscard]] std::uint64_t committed_events() const noexcept {
    return committed_events_;
  }
  [[nodiscard]] std::optional<std::uint64_t>
  last_journal_sequence() const noexcept override {
    return writer_.last_journal_sequence();
  }
  [[nodiscard]] std::optional<std::uint64_t>
  next_journal_sequence() const noexcept {
    return next_journal_sequence_;
  }

private:
  journal::JournalFileWriter writer_;
  std::optional<std::uint64_t> next_journal_sequence_;
  std::uint64_t committed_events_ = 0;
  JournalCommitterStatus status_ = JournalCommitterStatus::WriterUnavailable;
};

} // namespace core
