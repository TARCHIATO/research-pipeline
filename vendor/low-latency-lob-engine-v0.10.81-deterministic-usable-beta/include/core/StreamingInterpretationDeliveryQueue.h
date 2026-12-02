#ifndef CORE_STREAMING_INTERPRETATION_DELIVERY_QUEUE_H
#define CORE_STREAMING_INTERPRETATION_DELIVERY_QUEUE_H

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

#include "core/BoundedInterpretationDeliveryQueue.h"

namespace core::interpretation {

enum class StreamingDeliveryCommandType : std::uint8_t {
    Record,
    AbortTransaction,
};

struct StreamingDeliveryCommand final {
    StreamingDeliveryCommandType type = StreamingDeliveryCommandType::Record;
    InterpretationDeliveryRecord record{};
    std::uint64_t transaction_id = 0;
};

struct StreamingDeliveryQueueStatus final {
    std::size_t capacity = 0;
    std::size_t queued_commands = 0;
    std::size_t high_watermark = 0;
    std::uint64_t records_enqueued = 0;
    std::uint64_t records_dequeued = 0;
    std::uint64_t abort_commands = 0;
    std::uint64_t transactions_committed = 0;
    std::uint64_t transactions_aborted = 0;
    std::uint64_t producer_waits = 0;
    std::uint64_t producer_timeouts = 0;
    std::uint64_t rejections = 0;
    bool failed = false;
    bool closed = false;
};

// Bounded SPSC command queue for transactions larger than the ring. Records
// become visible to the consumer incrementally. One extra physical slot is
// reserved for a rollback command, so a rejected transaction prefix can
// always be withdrawn by the consumer-side writer.
class StreamingInterpretationDeliveryQueue final
    : public InterpretationDeliverySink {
public:
    struct Config final {
        std::size_t capacity = 65'536;
        std::size_t maximum_transaction_records = 1'000'002;
        std::uint32_t producer_wait_ms = 1000;
    };

    StreamingInterpretationDeliveryQueue();
    explicit StreamingInterpretationDeliveryQueue(Config config);

    StreamingInterpretationDeliveryQueue(
        const StreamingInterpretationDeliveryQueue&) = delete;
    StreamingInterpretationDeliveryQueue& operator=(
        const StreamingInterpretationDeliveryQueue&) = delete;

    [[nodiscard]] bool begin_snapshot(
        const InterpretationSnapshotHeader& header) noexcept override;
    [[nodiscard]] bool snapshot_instrument(
        const InterpretationInstrument& instrument) noexcept override;
    [[nodiscard]] bool snapshot_order(
        const InterpretationOrder& order) noexcept override;
    [[nodiscard]] bool commit_snapshot() noexcept override;
    void abort_snapshot() noexcept override;
    [[nodiscard]] bool begin_replay(
        const InterpretationControlResponse& response) noexcept override;
    [[nodiscard]] bool replay_event(
        const InterpretationEvent& event) noexcept override;
    [[nodiscard]] bool commit_replay() noexcept override;
    void abort_replay() noexcept override;
    [[nodiscard]] bool live_event(
        const InterpretationEvent& event) noexcept override;
    void close() noexcept override;
    void fail() noexcept;

    [[nodiscard]] bool try_pop(StreamingDeliveryCommand& command) noexcept;
    [[nodiscard]] bool ready() const noexcept override;
    [[nodiscard]] std::size_t queued_records() const noexcept override;
    [[nodiscard]] std::size_t queue_capacity() const noexcept override;
    [[nodiscard]] std::uint64_t rejection_count() const noexcept override;
    [[nodiscard]] bool failed() const noexcept override;
    [[nodiscard]] bool transaction_active() const noexcept override;
    [[nodiscard]] StreamingDeliveryQueueStatus status() const noexcept;

private:
    enum class Transaction : std::uint8_t { None, Snapshot, Replay };

    [[nodiscard]] bool begin_transaction(
        Transaction transaction, std::size_t advertised_records,
        InterpretationDeliveryRecord record) noexcept;
    [[nodiscard]] bool stage(InterpretationDeliveryRecord record) noexcept;
    [[nodiscard]] bool commit(
        Transaction transaction, DeliveryRecordType type) noexcept;
    void abort(Transaction transaction) noexcept;
    [[nodiscard]] bool publish(
        const StreamingDeliveryCommand& command, bool control) noexcept;
    void reject(bool timeout = false) noexcept;
    [[nodiscard]] std::uint64_t next_transaction_id() noexcept;
    void update_high_watermark(std::size_t value) noexcept;

    Config config_;
    std::vector<StreamingDeliveryCommand> slots_;
    alignas(64) std::atomic<std::uint64_t> head_{0};
    alignas(64) std::atomic<std::uint64_t> tail_{0};
    std::atomic<std::size_t> high_watermark_{0};
    std::atomic<std::uint64_t> records_enqueued_{0};
    std::atomic<std::uint64_t> records_dequeued_{0};
    std::atomic<std::uint64_t> abort_commands_{0};
    std::atomic<std::uint64_t> transactions_committed_{0};
    std::atomic<std::uint64_t> transactions_aborted_{0};
    std::atomic<std::uint64_t> producer_waits_{0};
    std::atomic<std::uint64_t> producer_timeouts_{0};
    std::atomic<std::uint64_t> rejections_{0};
    std::atomic<std::uint32_t> producer_waiters_{0};
    std::atomic_bool failed_{false};
    std::atomic_bool closed_{false};
    std::atomic_bool transaction_active_{false};
    Transaction transaction_ = Transaction::None;
    std::uint64_t transaction_id_ = 0;
    std::size_t expected_transaction_records_ = 0;
    std::size_t transaction_records_ = 0;
    std::uint64_t next_transaction_id_ = 1;
    mutable std::mutex space_mutex_;
    std::condition_variable space_available_;
};

}  // namespace core::interpretation

#endif
