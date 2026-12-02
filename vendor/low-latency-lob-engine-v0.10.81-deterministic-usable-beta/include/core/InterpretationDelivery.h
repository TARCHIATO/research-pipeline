#ifndef CORE_INTERPRETATION_DELIVERY_H
#define CORE_INTERPRETATION_DELIVERY_H

#include <cstdint>

#include "core/InterpretationProtocol.h"

namespace core::interpretation {

// A sink owns the visibility boundary for externally consumed interpretation
// data. Snapshot and replay callbacks form transactions: records received
// before commit must remain invisible to readers, and abort must discard every
// staged record. Live events are individually atomic.
class InterpretationDeliverySink {
public:
    virtual ~InterpretationDeliverySink() = default;

    [[nodiscard]] virtual bool begin_snapshot(
        const InterpretationSnapshotHeader& header) noexcept = 0;
    [[nodiscard]] virtual bool snapshot_instrument(
        const InterpretationInstrument& instrument) noexcept = 0;
    [[nodiscard]] virtual bool snapshot_order(
        const InterpretationOrder& order) noexcept = 0;
    [[nodiscard]] virtual bool commit_snapshot() noexcept = 0;
    virtual void abort_snapshot() noexcept = 0;

    [[nodiscard]] virtual bool begin_replay(
        const InterpretationControlResponse& response) noexcept = 0;
    [[nodiscard]] virtual bool replay_event(
        const InterpretationEvent& event) noexcept = 0;
    [[nodiscard]] virtual bool commit_replay() noexcept = 0;
    virtual void abort_replay() noexcept = 0;

    [[nodiscard]] virtual bool live_event(
        const InterpretationEvent& event) noexcept = 0;
    virtual void close() noexcept = 0;

    // Optional low-cardinality health telemetry for bounded sinks.
    [[nodiscard]] virtual bool ready() const noexcept { return true; }
    [[nodiscard]] virtual std::size_t queued_records() const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::size_t queue_capacity() const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t rejection_count() const noexcept {
        return 0;
    }
    [[nodiscard]] virtual bool failed() const noexcept { return false; }
    [[nodiscard]] virtual std::uint64_t persisted_records() const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t current_segment_records()
        const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t current_segment_committed_bytes()
        const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t rotation_failure_count()
        const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t rotation_success_count()
        const noexcept {
        return 0;
    }
    [[nodiscard]] virtual bool transaction_active() const noexcept {
        return false;
    }
    [[nodiscard]] virtual std::uint64_t segment_catalog_segments()
        const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t segment_catalog_capacity_remaining()
        const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t failure_count() const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t producer_wait_count() const noexcept {
        return 0;
    }
    [[nodiscard]] virtual std::uint64_t producer_timeout_count()
        const noexcept {
        return 0;
    }
};

enum class DeliveryState : std::uint8_t {
    Idle,
    Snapshot,
    Replay,
    Failed,
    Closed,
};

enum class DeliveryError : std::uint8_t {
    None,
    InvalidTransition,
    InvalidPayload,
    SinkRejected,
    UpstreamRejected,
    Closed,
};

struct DeliveryStatus final {
    DeliveryState state = DeliveryState::Idle;
    DeliveryError last_error = DeliveryError::None;
    std::uint64_t live_events = 0;
    std::uint64_t snapshot_transactions = 0;
    std::uint64_t snapshot_records = 0;
    std::uint64_t snapshot_commits = 0;
    std::uint64_t snapshot_aborts = 0;
    std::uint64_t replay_transactions = 0;
    std::uint64_t replay_events = 0;
    std::uint64_t replay_commits = 0;
    std::uint64_t replay_aborts = 0;
    std::uint64_t failures = 0;
};

// Transport-neutral transaction coordinator. It does not allocate or perform
// I/O and may be used without a sink when delivery is intentionally disabled.
class InterpretationDeliveryCoordinator final {
public:
    explicit InterpretationDeliveryCoordinator(
        InterpretationDeliverySink* sink = nullptr) noexcept;

    [[nodiscard]] bool deliver_stream(
        FrameType type, const FramePayload& payload) noexcept;
    [[nodiscard]] bool begin_replay(
        const InterpretationControlResponse& response) noexcept;
    [[nodiscard]] bool replay_event(
        const InterpretationEvent& event) noexcept;
    [[nodiscard]] bool commit_replay() noexcept;

    // Aborts staged output when framing or semantic validation invalidates the
    // current upstream generation.
    void fail_generation() noexcept;

    // A new transport generation may reset a failed coordinator. Any active
    // transaction is aborted first; a closed coordinator cannot be reopened.
    void reset() noexcept;
    void close() noexcept;

    [[nodiscard]] const DeliveryStatus& status() const noexcept {
        return status_;
    }
    [[nodiscard]] InterpretationDeliverySink* sink() const noexcept {
        return sink_;
    }

private:
    [[nodiscard]] bool fail(DeliveryError error) noexcept;
    void abort_active() noexcept;

    InterpretationDeliverySink* sink_ = nullptr;
    DeliveryStatus status_{};
};

}  // namespace core::interpretation

#endif
