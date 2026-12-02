#include "core/InterpretationReplayHistory.h"

#include <utility>

namespace core::interpretation {

InterpretationReplayHistory::InterpretationReplayHistory()
    : InterpretationReplayHistory(Config{0, 0}) {}

InterpretationReplayHistory::InterpretationReplayHistory(Config config)
    : config_(config) {}

void InterpretationReplayHistory::refresh_window() noexcept {
    if (entries_.empty()) {
        stats_.events_retained = 0;
        stats_.bytes_retained = 0;
        stats_.first_sequence = 0;
        stats_.last_sequence = snapshot_sequence_;
        return;
    }
    stats_.events_retained = entries_.size();
    stats_.bytes_retained = bytes_;
    stats_.first_sequence = entries_.front().sequence;
    stats_.last_sequence = entries_.back().sequence;
}

bool InterpretationReplayHistory::append(
    const InterpretationEvent& event) noexcept {
    if (!enabled()) return false;
    if (event.kinetic_sequence == 0 ||
        (event.record_type == static_cast<std::uint8_t>(InterpretationRecordType::Control) &&
         event.control_kind == static_cast<std::uint8_t>(InterpretationControlKind::SnapshotReady))) {
        ++stats_.append_failures;
        return false;
    }
    const auto encoded = ProtocolCodec::encode_event(event);
    if (!encoded || encoded->empty() ||
        encoded->size() > config_.maximum_bytes) {
        ++stats_.append_failures;
        return false;
    }
    if (!entries_.empty() && event.kinetic_sequence !=
                              entries_.back().sequence + 1) {
        ++stats_.append_failures;
        return false;
    }
    try {
        entries_.push_back({event.kinetic_sequence, std::move(*encoded)});
    } catch (...) {
        ++stats_.append_failures;
        return false;
    }
    bytes_ += entries_.back().frame.size();
    while (entries_.size() > config_.maximum_events ||
           bytes_ > config_.maximum_bytes) {
        bytes_ -= entries_.front().frame.size();
        entries_.pop_front();
        ++stats_.evictions;
    }
    refresh_window();
    return true;
}

void InterpretationReplayHistory::reset_after_snapshot(
    std::uint64_t snapshot_sequence) noexcept {
    entries_.clear();
    bytes_ = 0;
    snapshot_sequence_ = snapshot_sequence;
    ++stats_.resets;
    refresh_window();
}

ReplayHistoryRangeResult InterpretationReplayHistory::range_after(
    std::uint64_t last_applied_sequence) const {
    if (!enabled()) return {std::nullopt, ReplayHistoryError::Disabled};
    if (entries_.empty()) return {std::nullopt, ReplayHistoryError::Empty};
    const auto first = entries_.front().sequence;
    const auto last = entries_.back().sequence;
    if (last_applied_sequence > last)
        return {std::nullopt, ReplayHistoryError::AheadOfWindow};
    if (last_applied_sequence < first - 1)
        return {std::nullopt, ReplayHistoryError::BeforeWindow};
    ReplayHistoryRange result;
    result.first_sequence = last_applied_sequence + 1;
    result.last_sequence = last;
    try {
        result.frames.reserve(static_cast<std::size_t>(last -
                                                       last_applied_sequence));
        for (const auto& entry : entries_) {
            if (entry.sequence > last_applied_sequence)
                result.frames.push_back(entry.frame);
        }
    } catch (...) {
        return {std::nullopt, ReplayHistoryError::AllocationFailure};
    }
    return {std::move(result), ReplayHistoryError::None};
}

}  // namespace core::interpretation
