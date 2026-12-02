#ifndef CORE_INTERPRETATION_CONSUMER_H
#define CORE_INTERPRETATION_CONSUMER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/InterpretationReplayValidator.h"

namespace core::interpretation {

enum class ConsumerState : std::uint8_t {
    AwaitingSnapshot,
    Snapshot,
    Live,
    Replay,
    ResyncRequired,
    Closed,
};

enum class ConsumerError : std::uint8_t {
    None,
    MalformedFrame,
    UnexpectedFrame,
    SequenceGap,
    DuplicateSequence,
    SourceIdentityChanged,
    SnapshotNotAuthoritative,
    SnapshotSequenceRegression,
    SnapshotCountMismatch,
    SnapshotDuplicateRecord,
    SnapshotLimitExceeded,
    ManualResynchronization,
    ReplayNotPermitted,
    ReplayUnavailable,
    ReplayValidationFailed,
    ReplayEmptyRecovery,
    ReplayApplicationFailed,
    Closed,
};

struct ConsumeResult final {
    bool accepted = false;
    std::size_t consumed = 0;
    ConsumerError error = ConsumerError::None;
    bool resync_required = false;
};

struct ConsumerStatus final {
    ConsumerState state = ConsumerState::AwaitingSnapshot;
    std::optional<lob::domain::SourceIdentity> source;
    std::uint64_t frames_accepted = 0;
    std::uint64_t frames_rejected = 0;
    std::uint64_t duplicate_sequences = 0;
    std::uint64_t sequence_gaps = 0;
    std::uint64_t resynchronizations = 0;
    std::uint64_t replays_completed = 0;
    std::uint64_t replay_failures = 0;
    std::uint64_t replay_frames_applied = 0;
    std::uint64_t last_kinetic_sequence = 0;
    std::uint64_t snapshot_feed_sequence = 0;
    std::uint64_t snapshot_kinetic_sequence = 0;
    std::uint32_t snapshot_instrument_count = 0;
    std::uint64_t snapshot_order_count = 0;
    StateDigest snapshot_state_digest{};
    ConsumerError last_error = ConsumerError::None;
    DecodeError last_decode_error = DecodeError::None;
    ReplayBatchError last_replay_error = ReplayBatchError::None;
    ReplayUnavailableReason last_replay_unavailable_reason =
        ReplayUnavailableReason::None;
};

struct ReplayConsumeResult final {
    bool recovered = false;
    std::size_t frames_applied = 0;
    ConsumerError error = ConsumerError::None;
    ReplayBatchError validation_error = ReplayBatchError::None;
    ReplayUnavailableReason unavailable_reason = ReplayUnavailableReason::None;
    bool snapshot_required = false;
};

// Validates the consumer-facing stream independently from its transport.
// This object does not apply events to a book: a client may first persist or
// decode the accepted frame and then hand it to its own state model. The
// state machine is bounded by the advertised snapshot limits and has an
// explicit resynchronization barrier after a loss or source change.
class InterpretationConsumer final {
public:
    struct Config final {
        bool require_snapshot_before_events = true;
        std::uint32_t maximum_snapshot_instruments = 1'000'000;
        std::uint64_t maximum_snapshot_orders = 10'000'000;
        std::size_t maximum_replay_frames = 1'000'000;
        std::size_t maximum_replay_bytes = 64u * 1024u * 1024u;
    };

    InterpretationConsumer();
    explicit InterpretationConsumer(Config config);

    [[nodiscard]] ConsumeResult consume(
        std::span<const std::uint8_t> bytes);

    // Validates the complete replay batch before accepting its first frame.
    // A successful transaction leaves the consumer live at the advertised
    // final sequence; any failure preserves a resynchronization barrier.
    [[nodiscard]] ReplayConsumeResult apply_replay(
        std::uint64_t request_id,
        const InterpretationControlResponse& response,
        std::span<const std::vector<std::uint8_t>> frames);

    // A snapshot header is the only operation that can leave
    // ResyncRequired. The next complete snapshot must end successfully before
    // live events are accepted again.
    void request_resynchronization() noexcept;
    void close() noexcept;

    [[nodiscard]] ConsumerState state() const noexcept { return state_; }
    [[nodiscard]] const ConsumerStatus& status() const noexcept { return status_; }

private:
    [[nodiscard]] ConsumeResult reject(ConsumerError error,
                                       DecodeError decode_error = DecodeError::None) noexcept;
    [[nodiscard]] ConsumeResult accept_frame(std::size_t consumed) noexcept;
    [[nodiscard]] ConsumeResult consume_event(
        const InterpretationEvent& event, std::size_t consumed) noexcept;
    [[nodiscard]] ConsumeResult consume_snapshot_header(
        const InterpretationSnapshotHeader& header, std::size_t consumed);
    [[nodiscard]] ConsumeResult consume_snapshot_instrument(
        const InterpretationInstrument& instrument, std::size_t consumed) noexcept;
    [[nodiscard]] ConsumeResult consume_snapshot_order(
        const InterpretationOrder& order, std::size_t consumed) noexcept;
    [[nodiscard]] ConsumeResult consume_snapshot_end(std::size_t consumed) noexcept;

    Config config_;
    ConsumerState state_ = ConsumerState::AwaitingSnapshot;
    ConsumerStatus status_{};
    std::optional<InterpretationSnapshotHeader> snapshot_header_;
    std::vector<std::uint32_t> snapshot_instrument_ids_;
    std::vector<std::uint64_t> snapshot_order_ids_;
    bool snapshot_orders_started_ = false;
    bool has_kinetic_sequence_ = false;
    InterpretationReplayValidator replay_validator_;
};

}  // namespace core::interpretation

#endif
