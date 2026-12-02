#ifndef CORE_INTERPRETATION_RECOVERY_STATE_MACHINE_H
#define CORE_INTERPRETATION_RECOVERY_STATE_MACHINE_H

#include <cstdint>

#include "core/InterpretationConsumer.h"
#include "core/InterpretationStreamDecoder.h"

namespace core::interpretation {

enum class RecoveryState : std::uint8_t {
    AwaitingSnapshot,
    Live,
    ReplayRequired,
    ReplayInFlight,
    SnapshotRequired,
    SnapshotRequestInFlight,
    AcknowledgementRequired,
    Failed,
    Closed,
};

enum class RecoveryAction : std::uint8_t {
    None,
    RequestReplay,
    RequestSnapshot,
    Acknowledge,
    Stop,
};

enum class RecoveryError : std::uint8_t {
    None,
    InvalidTransition,
    StreamFailed,
    ReplayFailed,
    SnapshotRequestRejected,
    AcknowledgementRejected,
    SequenceMismatch,
    Closed,
};

struct RecoveryDecision final {
    RecoveryAction action = RecoveryAction::None;
    RecoveryError error = RecoveryError::None;
    std::uint64_t sequence = 0;
};

struct RecoveryStatus final {
    RecoveryState state = RecoveryState::AwaitingSnapshot;
    RecoveryError last_error = RecoveryError::None;
    std::uint64_t pending_sequence = 0;
    std::uint64_t replay_attempts = 0;
    std::uint64_t replay_successes = 0;
    std::uint64_t snapshot_fallbacks = 0;
    std::uint64_t snapshots_completed = 0;
    std::uint64_t acknowledgements = 0;
    std::uint64_t failures = 0;
};

// Pure client-side decision state. I/O owners execute the returned action and
// report its result; this class never opens a socket or mutates producer state.
class InterpretationRecoveryStateMachine final {
public:
    struct Config final {
        bool await_initial_snapshot = true;
    };

    InterpretationRecoveryStateMachine();
    explicit InterpretationRecoveryStateMachine(Config config);

    [[nodiscard]] RecoveryDecision observe_stream(
        const StreamConsumeResult& stream,
        const ConsumerStatus& consumer) noexcept;
    [[nodiscard]] RecoveryDecision mark_replay_started() noexcept;
    [[nodiscard]] RecoveryDecision observe_replay(
        const ReplayConsumeResult& replay,
        const ConsumerStatus& consumer) noexcept;
    [[nodiscard]] RecoveryDecision mark_snapshot_request_started() noexcept;
    [[nodiscard]] RecoveryDecision observe_snapshot_request(
        const InterpretationControlResponse& response) noexcept;
    [[nodiscard]] RecoveryDecision observe_acknowledgement(
        const InterpretationControlResponse& response) noexcept;
    [[nodiscard]] RecoveryDecision fail_stream() noexcept;
    void close() noexcept;

    [[nodiscard]] const RecoveryStatus& status() const noexcept {
        return status_;
    }

private:
    [[nodiscard]] RecoveryDecision fail(RecoveryError error) noexcept;
    [[nodiscard]] RecoveryDecision require_acknowledgement(
        std::uint64_t sequence) noexcept;

    RecoveryStatus status_{};
};

}  // namespace core::interpretation

#endif
