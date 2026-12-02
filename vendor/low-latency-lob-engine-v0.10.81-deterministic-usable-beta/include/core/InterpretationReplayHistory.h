#ifndef CORE_INTERPRETATION_REPLAY_HISTORY_H
#define CORE_INTERPRETATION_REPLAY_HISTORY_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

#include "core/InterpretationProtocol.h"

namespace core::interpretation {

enum class ReplayHistoryError : std::uint8_t {
    None,
    Disabled,
    Empty,
    BeforeWindow,
    AheadOfWindow,
    InvalidFrame,
    AllocationFailure,
};

struct ReplayHistoryStats final {
    std::uint64_t events_retained = 0;
    std::uint64_t bytes_retained = 0;
    std::uint64_t evictions = 0;
    std::uint64_t append_failures = 0;
    std::uint64_t resets = 0;
    std::uint64_t first_sequence = 0;
    std::uint64_t last_sequence = 0;
};

struct ReplayHistoryRange final {
    std::uint64_t first_sequence = 0;
    std::uint64_t last_sequence = 0;
    std::vector<std::vector<std::uint8_t>> frames;
};

struct ReplayHistoryRangeResult final {
    std::optional<ReplayHistoryRange> range;
    ReplayHistoryError error = ReplayHistoryError::None;

    [[nodiscard]] explicit operator bool() const noexcept {
        return range.has_value() && error == ReplayHistoryError::None;
    }
};

// Owner-thread bounded retention for normalized interpretation event frames.
// It deliberately stores canonical wire bytes, not in-process event layouts,
// so a later replay endpoint can reuse the exact consumer-facing contract.
class InterpretationReplayHistory final {
public:
    struct Config final {
        std::size_t maximum_events = 0;
        std::size_t maximum_bytes = 0;
    };

    InterpretationReplayHistory();
    explicit InterpretationReplayHistory(Config config);

    InterpretationReplayHistory(const InterpretationReplayHistory&) = delete;
    InterpretationReplayHistory& operator=(
        const InterpretationReplayHistory&) = delete;

    // Appends one event. SnapshotReady boundary markers are rejected: a
    // successful snapshot reset defines the replay origin. Other control and
    // quality events remain in the sequence so replay continuity is exact.
    [[nodiscard]] bool append(const InterpretationEvent& event) noexcept;

    // Clears all retained frames and establishes the sequence immediately
    // before the next event as the new replay origin.
    void reset_after_snapshot(std::uint64_t snapshot_sequence) noexcept;

    // Returns events strictly after last_applied_sequence when the complete
    // range is still retained. A range outside the bounded window fails
    // closed instead of returning a partial replay.
    [[nodiscard]] ReplayHistoryRangeResult range_after(
        std::uint64_t last_applied_sequence) const;

    [[nodiscard]] bool enabled() const noexcept {
        return config_.maximum_events != 0 && config_.maximum_bytes != 0;
    }
    [[nodiscard]] const ReplayHistoryStats& stats() const noexcept {
        return stats_;
    }

private:
    struct Entry final {
        std::uint64_t sequence = 0;
        std::vector<std::uint8_t> frame;
    };

    void refresh_window() noexcept;

    Config config_;
    std::deque<Entry> entries_;
    std::size_t bytes_ = 0;
    std::uint64_t snapshot_sequence_ = 0;
    ReplayHistoryStats stats_{};
};

}  // namespace core::interpretation

#endif
