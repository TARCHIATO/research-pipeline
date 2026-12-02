#ifndef CORE_BOUNDED_INTERPRETATION_DELIVERY_QUEUE_H
#define CORE_BOUNDED_INTERPRETATION_DELIVERY_QUEUE_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/InterpretationDelivery.h"

namespace core::interpretation {

enum class DeliveryRecordType : std::uint8_t {
    SnapshotBegin,
    SnapshotInstrument,
    SnapshotOrder,
    SnapshotCommit,
    ReplayBegin,
    ReplayEvent,
    ReplayCommit,
    LiveEvent,
};

// A value-only downstream record. Only the field selected by type is
// meaningful. transaction_id is zero for live events and non-zero between a
// transaction's begin and commit records.
struct InterpretationDeliveryRecord final {
    DeliveryRecordType type = DeliveryRecordType::LiveEvent;
    std::uint64_t transaction_id = 0;
    InterpretationSnapshotHeader snapshot_header{};
    InterpretationInstrument instrument{};
    InterpretationOrder order{};
    InterpretationControlResponse replay_header{};
    InterpretationEvent event{};
};

struct BoundedDeliveryQueueStatus final {
    std::size_t capacity = 0;
    std::size_t queued_records = 0;
    std::size_t high_watermark = 0;
    std::uint64_t records_enqueued = 0;
    std::uint64_t records_dequeued = 0;
    std::uint64_t transactions_committed = 0;
    std::uint64_t transactions_aborted = 0;
    std::uint64_t rejections = 0;
    bool failed = false;
    bool closed = false;
};

// Dynamically sized, preallocated SPSC queue. The producer is the supervised
// interpretation client and the consumer is one downstream worker. A complete
// snapshot or replay is published with one release-store, so the consumer can
// never observe a prefix of a transaction.
class BoundedInterpretationDeliveryQueue final
    : public InterpretationDeliverySink {
public:
    struct Config final {
        std::size_t capacity = 65'536;
        std::size_t maximum_transaction_records = 65'536;
    };

    BoundedInterpretationDeliveryQueue();
    explicit BoundedInterpretationDeliveryQueue(Config config);

    BoundedInterpretationDeliveryQueue(
        const BoundedInterpretationDeliveryQueue&) = delete;
    BoundedInterpretationDeliveryQueue& operator=(
        const BoundedInterpretationDeliveryQueue&) = delete;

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

    [[nodiscard]] bool try_pop(
        InterpretationDeliveryRecord& record) noexcept;
    [[nodiscard]] bool ready() const noexcept override;
    [[nodiscard]] std::size_t queued_records() const noexcept override;
    [[nodiscard]] std::size_t queue_capacity() const noexcept override;
    [[nodiscard]] std::uint64_t rejection_count() const noexcept override;
    [[nodiscard]] bool failed() const noexcept override;
    [[nodiscard]] BoundedDeliveryQueueStatus status() const noexcept;

private:
    enum class Transaction : std::uint8_t { None, Snapshot, Replay };

    [[nodiscard]] bool begin_transaction(
        Transaction transaction, std::size_t advertised_records,
        InterpretationDeliveryRecord record) noexcept;
    [[nodiscard]] bool stage(InterpretationDeliveryRecord record) noexcept;
    [[nodiscard]] bool commit(
        Transaction transaction, DeliveryRecordType commit_type) noexcept;
    [[nodiscard]] bool publish_staged() noexcept;
    [[nodiscard]] bool publish_one(
        const InterpretationDeliveryRecord& record) noexcept;
    void abort(Transaction transaction) noexcept;
    void reject() noexcept;
    [[nodiscard]] std::uint64_t next_transaction_id() noexcept;
    void update_high_watermark(std::size_t value) noexcept;

    Config config_;
    std::vector<InterpretationDeliveryRecord> slots_;
    std::vector<InterpretationDeliveryRecord> staging_;
    alignas(64) std::atomic<std::uint64_t> head_{0};
    alignas(64) std::atomic<std::uint64_t> tail_{0};
    std::atomic<std::size_t> high_watermark_{0};
    std::atomic<std::uint64_t> records_enqueued_{0};
    std::atomic<std::uint64_t> records_dequeued_{0};
    std::atomic<std::uint64_t> transactions_committed_{0};
    std::atomic<std::uint64_t> transactions_aborted_{0};
    std::atomic<std::uint64_t> rejections_{0};
    std::atomic_bool failed_{false};
    std::atomic_bool closed_{false};
    Transaction transaction_ = Transaction::None;
    std::uint64_t transaction_id_ = 0;
    std::size_t expected_transaction_records_ = 0;
    std::uint64_t next_transaction_id_ = 1;
};

}  // namespace core::interpretation

#endif
