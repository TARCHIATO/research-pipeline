#include "kinetic/sequencing/SequenceAnalyzer.h"

#include <limits>

namespace kinetic::sequencing {

Observation SequenceAnalyzer::observe(const std::uint64_t session_id,
                                       const std::uint64_t sequence) noexcept {
    Observation result{};
    result.expected_sequence = expected_;
    result.received_sequence = sequence;
    result.session_id = session_id;

    if (sequence == std::numeric_limits<std::uint64_t>::max() ||
        session_id == 0U) {
        return result;
    }

    if (!initialized_) {
        initialized_ = true;
        session_id_ = session_id;
        expected_ = sequence + 1U;
        remember(sequence);
        result.disposition = Disposition::First;
        result.expected_sequence = sequence;
        return result;
    }

    if (session_id != session_id_) {
        session_id_ = session_id;
        expected_ = sequence + 1U;
        recent_size_ = 0U;
        recent_cursor_ = 0U;
        remember(sequence);
        result.disposition = Disposition::SessionChanged;
        result.expected_sequence = sequence;
        return result;
    }

    if (wasRecent(sequence)) {
        result.disposition = Disposition::Duplicate;
        return result;
    }

    if (sequence == expected_) {
        ++expected_;
        remember(sequence);
        result.disposition = Disposition::Contiguous;
        result.expected_sequence = sequence;
        return result;
    }

    if (sequence > expected_) {
        result.disposition = Disposition::Gap;
        result.missing_first = expected_;
        result.missing_last = sequence - 1U;
        expected_ = sequence + 1U;
        remember(sequence);
        return result;
    }

    result.disposition = Disposition::Reorder;
    remember(sequence);
    return result;
}

void SequenceAnalyzer::seed(const std::uint64_t session_id,
                            const std::uint64_t next_sequence) noexcept {
    initialized_ = session_id != 0U && next_sequence != 0U;
    session_id_ = session_id;
    expected_ = next_sequence;
    recent_size_ = 0U;
    recent_cursor_ = 0U;
}

void SequenceAnalyzer::reset() noexcept {
    initialized_ = false;
    session_id_ = 0U;
    expected_ = 0U;
    recent_size_ = 0U;
    recent_cursor_ = 0U;
}

bool SequenceAnalyzer::wasRecent(const std::uint64_t sequence) const noexcept {
    for (std::size_t i = 0U; i < recent_size_; ++i) {
        if (recent_[i] == sequence) {
            return true;
        }
    }
    return false;
}

void SequenceAnalyzer::remember(const std::uint64_t sequence) noexcept {
    recent_[recent_cursor_] = sequence;
    recent_cursor_ = (recent_cursor_ + 1U) % kRecentCapacity;
    if (recent_size_ < kRecentCapacity) {
        ++recent_size_;
    }
}

}  // namespace kinetic::sequencing
