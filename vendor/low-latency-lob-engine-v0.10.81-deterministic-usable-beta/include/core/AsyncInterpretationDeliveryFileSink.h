#ifndef CORE_ASYNC_INTERPRETATION_DELIVERY_FILE_SINK_H
#define CORE_ASYNC_INTERPRETATION_DELIVERY_FILE_SINK_H

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "core/InterpretationDeliveryCatalogChainRotationTransaction.h"
#include "core/InterpretationDeliveryCatalogEpochTransaction.h"
#include "core/InterpretationDeliveryFile.h"
#include "core/InterpretationDeliverySegmentRotation.h"
#include "core/StreamingInterpretationDeliveryQueue.h"

namespace core::interpretation {

struct AsyncDeliveryFileStatus final {
    StreamingDeliveryQueueStatus queue{};
    std::uint64_t persisted_records = 0;
    std::uint64_t current_segment_records = 0;
    std::uint64_t current_segment_committed_bytes = 0;
    std::uint64_t write_failures = 0;
    std::uint64_t rotation_successes = 0;
    std::uint64_t rotation_failures = 0;
    std::uint64_t segment_catalog_segments = 0;
    std::uint64_t segment_catalog_capacity_remaining = 0;
    bool repaired_incomplete_tail = false;
    bool admission_open = false;
    bool running = false;
    bool failed = false;
    bool closed = false;
};

enum class AsyncDeliveryRotationStatus : std::uint8_t {
    Rotated,
    Unavailable,
    AdmissionTimeout,
    TransactionActive,
    ActiveSegmentEmpty,
    ConfigurationMismatch,
    DrainFailed,
    StorageRotationFailed,
    SuccessorReopenFailed,
    CatalogCapacityExhausted,
};

struct AsyncDeliveryRotationResult final {
    AsyncDeliveryRotationStatus status =
        AsyncDeliveryRotationStatus::Unavailable;
    DeliverySegmentRotationResult storage{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == AsyncDeliveryRotationStatus::Rotated && storage;
    }
};

enum class AsyncDeliveryChainRotationKind : std::uint8_t {
    WithinEpoch,
    EpochTransition,
};

struct AsyncDeliveryChainRotationResult final {
    AsyncDeliveryRotationStatus status =
        AsyncDeliveryRotationStatus::Unavailable;
    std::optional<AsyncDeliveryChainRotationKind> kind;
    std::optional<DeliveryCatalogChainIdentity> published_chain;
    std::optional<DeliverySegmentCatalogIdentity> published_catalog;
    std::string successor_path;

    [[nodiscard]] explicit operator bool() const noexcept {
        return status == AsyncDeliveryRotationStatus::Rotated && kind &&
               published_chain && published_catalog &&
               !successor_path.empty();
    }
};

// Asynchronous application sink. Producer callbacks only touch the bounded
// SPSC handoff; all encoding, append, and synchronization run on one worker.
class AsyncInterpretationDeliveryFileSink final
    : public InterpretationDeliverySink {
public:
    struct Config final {
        std::string path;
        StreamingInterpretationDeliveryQueue::Config queue{};
        DeliveryFileLimits file{};
        DeliveryFileSyncMode sync_mode = DeliveryFileSyncMode::Data;
        bool repair_incomplete_tail = true;
        std::uint32_t idle_wait_ms = 1;
        std::uint64_t initial_segment_catalog_segments = 0;
        std::uint64_t segment_catalog_capacity = 0;
        IInterpretationDeliveryFileObserver* observer = nullptr;
    };

    explicit AsyncInterpretationDeliveryFileSink(Config config);
    ~AsyncInterpretationDeliveryFileSink() override;

    AsyncInterpretationDeliveryFileSink(
        const AsyncInterpretationDeliveryFileSink&) = delete;
    AsyncInterpretationDeliveryFileSink& operator=(
        const AsyncInterpretationDeliveryFileSink&) = delete;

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

    [[nodiscard]] bool ready() const noexcept override;
    [[nodiscard]] std::size_t queued_records() const noexcept override;
    [[nodiscard]] std::size_t queue_capacity() const noexcept override;
    [[nodiscard]] std::uint64_t rejection_count() const noexcept override;
    [[nodiscard]] bool failed() const noexcept override;
    [[nodiscard]] std::uint64_t persisted_records() const noexcept override;
    [[nodiscard]] std::uint64_t current_segment_records()
        const noexcept override;
    [[nodiscard]] std::uint64_t current_segment_committed_bytes()
        const noexcept override;
    [[nodiscard]] std::uint64_t rotation_failure_count()
        const noexcept override;
    [[nodiscard]] std::uint64_t rotation_success_count()
        const noexcept override;
    [[nodiscard]] bool transaction_active() const noexcept override;
    [[nodiscard]] std::uint64_t segment_catalog_segments()
        const noexcept override;
    [[nodiscard]] std::uint64_t segment_catalog_capacity_remaining()
        const noexcept override;
    [[nodiscard]] std::uint64_t failure_count() const noexcept override;
    [[nodiscard]] std::uint64_t producer_wait_count() const noexcept override;
    [[nodiscard]] std::uint64_t producer_timeout_count()
        const noexcept override;
    // The caller must first stop upstream producer callbacks. This method then
    // closes the local admission gate, drains and synchronizes the worker,
    // rotates storage, opens the published successor, and resumes the worker.
    [[nodiscard]] AsyncDeliveryRotationResult rotate_segment(
        const std::string& delivery_base_path,
        const std::string& catalog_path,
        std::size_t retention_count = 2,
        DeliverySegmentCatalogCodecLimits limits = {},
        std::uint32_t admission_timeout_ms = 5000,
        core::IPersistenceBoundaryObserver* observer = nullptr) noexcept;
    // Chain-aware handoff. A non-full active catalog uses a within-epoch
    // transaction; a full active catalog is sealed into the next epoch.
    [[nodiscard]] AsyncDeliveryChainRotationResult rotate_chained_segment(
        const std::string& delivery_base_path,
        const std::string& catalog_base_path,
        const std::string& chain_path,
        std::size_t chain_retention_count = 2,
        DeliveryCatalogChainVerificationLimits limits = {},
        std::uint32_t admission_timeout_ms = 5000,
        core::IPersistenceBoundaryObserver* observer = nullptr) noexcept;
    [[nodiscard]] AsyncDeliveryFileStatus status() const noexcept;

private:
    [[nodiscard]] bool enter_producer() noexcept;
    void leave_producer() noexcept;
    void notify_worker() noexcept;
    void run() noexcept;
    [[nodiscard]] bool resume_rotation_worker() noexcept;
    [[nodiscard]] AsyncDeliveryRotationStatus quiesce_rotation_worker(
        std::uint32_t admission_timeout_ms,
        core::IPersistenceBoundaryObserver* observer) noexcept;
    [[nodiscard]] AsyncDeliveryRotationStatus release_rotation_writer(
        core::IPersistenceBoundaryObserver* observer) noexcept;
    [[nodiscard]] bool reopen_rotation_successor(
        const std::string& path, std::uint64_t catalog_segments,
        core::IPersistenceBoundaryObserver* observer) noexcept;

    Config config_;
    StreamingInterpretationDeliveryQueue queue_;
    std::unique_ptr<InterpretationDeliveryFileWriter> writer_;
    std::atomic_bool stop_requested_{false};
    std::atomic_bool running_{false};
    std::atomic_bool failed_{false};
    std::atomic_bool closed_{false};
    std::atomic_bool admission_open_{false};
    std::atomic<std::uint32_t> active_producers_{0};
    std::atomic<std::uint64_t> persisted_records_{0};
    std::atomic<std::uint64_t> current_segment_records_{0};
    std::atomic<std::uint64_t> current_segment_committed_bytes_{0};
    std::atomic<std::uint64_t> write_failures_{0};
    std::atomic<std::uint64_t> rotation_successes_{0};
    std::atomic<std::uint64_t> rotation_failures_{0};
    std::atomic<std::uint64_t> segment_catalog_segments_{0};
    std::atomic<std::uint64_t> segment_catalog_capacity_{0};
    std::uint64_t persisted_base_ = 0;
    bool repaired_incomplete_tail_ = false;
    std::mutex lifecycle_mutex_;
    std::mutex producer_mutex_;
    std::condition_variable producers_idle_;
    std::mutex wait_mutex_;
    std::condition_variable wake_;
    std::thread worker_;
};

}  // namespace core::interpretation

#endif
