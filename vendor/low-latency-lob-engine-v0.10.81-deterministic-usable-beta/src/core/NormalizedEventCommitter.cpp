#include "core/NormalizedEventCommitter.h"

#include <limits>
#include <span>
#include <utility>

namespace core {

JournalEventCommitter::JournalEventCommitter(
    std::string path, std::uint64_t expected_next_journal_sequence,
    const journal::JournalFileLimits &limits,
    journal::JournalSyncMode sync_mode, bool repair_incomplete_tail)
    : writer_(std::move(path), limits, sync_mode, repair_incomplete_tail),
      next_journal_sequence_(expected_next_journal_sequence) {
  if (!writer_.is_open())
    return;
  const auto existing_last = writer_.last_journal_sequence();
  if (!existing_last) {
    status_ = JournalCommitterStatus::Ready;
  } else if (*existing_last == std::numeric_limits<std::uint64_t>::max()) {
    next_journal_sequence_.reset();
    status_ = JournalCommitterStatus::SequenceExhausted;
  } else if (*existing_last + 1 != expected_next_journal_sequence) {
    status_ = JournalCommitterStatus::SequenceMismatch;
  } else {
    status_ = JournalCommitterStatus::Ready;
  }
}

bool JournalEventCommitter::ready() const noexcept {
  return writer_.is_open() && status_ == JournalCommitterStatus::Ready &&
         next_journal_sequence_.has_value();
}

bool JournalEventCommitter::commit(
    const lob::domain::NormalizedEvent &event) noexcept {
  if (!ready())
    return false;
  try {
    const auto events =
        std::span<const lob::domain::NormalizedEvent>{&event, 1};
    if (!writer_.append(events, *next_journal_sequence_)) {
      status_ = JournalCommitterStatus::Failed;
      return false;
    }
    ++committed_events_;
    if (*next_journal_sequence_ == std::numeric_limits<std::uint64_t>::max()) {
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

} // namespace core
