#include "core/AsyncInterpretationDeliveryFileSink.h"

#include <chrono>
#include <filesystem>
#include <utility>

namespace core::interpretation {

AsyncInterpretationDeliveryFileSink::AsyncInterpretationDeliveryFileSink(
    Config config)
    : config_(std::move(config)),
      queue_(config_.queue) {
    try {
        writer_ = std::make_unique<InterpretationDeliveryFileWriter>(
            config_.path, config_.file, config_.sync_mode,
            config_.repair_incomplete_tail, config_.observer);
    } catch (...) {
        failed_.store(true, std::memory_order_release);
        write_failures_.store(1, std::memory_order_relaxed);
        queue_.fail();
        return;
    }
    repaired_incomplete_tail_ = writer_->recovered_incomplete_tail();
    segment_catalog_segments_.store(
        config_.initial_segment_catalog_segments, std::memory_order_relaxed);
    segment_catalog_capacity_.store(
        config_.segment_catalog_capacity, std::memory_order_relaxed);
    persisted_records_.store(
        writer_->records_written(), std::memory_order_relaxed);
    current_segment_records_.store(
        writer_->records_written(), std::memory_order_relaxed);
    current_segment_committed_bytes_.store(
        writer_->committed_bytes(), std::memory_order_relaxed);
    if (!writer_->is_open() || config_.idle_wait_ms == 0) {
        failed_.store(true, std::memory_order_release);
        write_failures_.store(1, std::memory_order_relaxed);
        queue_.fail();
        return;
    }
    admission_open_.store(true, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    worker_ = std::thread([this] { run(); });
}

AsyncInterpretationDeliveryFileSink::~AsyncInterpretationDeliveryFileSink() {
    close();
}

void AsyncInterpretationDeliveryFileSink::notify_worker() noexcept {
    wake_.notify_one();
}

bool AsyncInterpretationDeliveryFileSink::enter_producer() noexcept {
    if (!admission_open_.load(std::memory_order_acquire)) return false;
    active_producers_.fetch_add(1, std::memory_order_acq_rel);
    if (!admission_open_.load(std::memory_order_acquire)) {
        leave_producer();
        return false;
    }
    return true;
}

void AsyncInterpretationDeliveryFileSink::leave_producer() noexcept {
    if (active_producers_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        std::lock_guard lock(producer_mutex_);
        producers_idle_.notify_all();
    }
}

bool AsyncInterpretationDeliveryFileSink::begin_snapshot(
    const InterpretationSnapshotHeader& header) noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.begin_snapshot(header);
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

bool AsyncInterpretationDeliveryFileSink::snapshot_instrument(
    const InterpretationInstrument& instrument) noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.snapshot_instrument(instrument);
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

bool AsyncInterpretationDeliveryFileSink::snapshot_order(
    const InterpretationOrder& order) noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.snapshot_order(order);
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

bool AsyncInterpretationDeliveryFileSink::commit_snapshot() noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.commit_snapshot();
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

void AsyncInterpretationDeliveryFileSink::abort_snapshot() noexcept {
    if (!enter_producer()) return;
    queue_.abort_snapshot();
    leave_producer();
    notify_worker();
}

bool AsyncInterpretationDeliveryFileSink::begin_replay(
    const InterpretationControlResponse& response) noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.begin_replay(response);
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

bool AsyncInterpretationDeliveryFileSink::replay_event(
    const InterpretationEvent& event) noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.replay_event(event);
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

bool AsyncInterpretationDeliveryFileSink::commit_replay() noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.commit_replay();
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

void AsyncInterpretationDeliveryFileSink::abort_replay() noexcept {
    if (!enter_producer()) return;
    queue_.abort_replay();
    leave_producer();
    notify_worker();
}

bool AsyncInterpretationDeliveryFileSink::live_event(
    const InterpretationEvent& event) noexcept {
    if (failed() || !enter_producer()) return false;
    const bool accepted = queue_.live_event(event);
    leave_producer();
    if (!accepted) return false;
    notify_worker();
    return true;
}

void AsyncInterpretationDeliveryFileSink::run() noexcept {
    for (;;) {
        StreamingDeliveryCommand command{};
        bool drained = false;
        while (queue_.try_pop(command)) {
            drained = true;
            const bool written = command.type ==
                    StreamingDeliveryCommandType::AbortTransaction
                ? writer_->abort_transaction(command.transaction_id)
                : writer_->append(command.record);
            if (!written) {
                write_failures_.fetch_add(1, std::memory_order_relaxed);
                failed_.store(true, std::memory_order_release);
                queue_.fail();
                running_.store(false, std::memory_order_release);
                return;
            }
            persisted_records_.store(
                persisted_base_ + writer_->records_written(),
                std::memory_order_release);
            current_segment_records_.store(
                writer_->records_written(), std::memory_order_release);
            current_segment_committed_bytes_.store(
                writer_->committed_bytes(), std::memory_order_release);
        }
        if (stop_requested_.load(std::memory_order_acquire)) break;
        if (!drained) {
            std::unique_lock lock(wait_mutex_);
            wake_.wait_for(lock, std::chrono::milliseconds(
                config_.idle_wait_ms), [this] {
                    return stop_requested_.load(std::memory_order_acquire) ||
                           queue_.queued_records() != 0;
                });
        }
    }
    if (!writer_ || !writer_->synchronize()) {
        write_failures_.fetch_add(1, std::memory_order_relaxed);
        failed_.store(true, std::memory_order_release);
        queue_.fail();
    }
    running_.store(false, std::memory_order_release);
}

void AsyncInterpretationDeliveryFileSink::close() noexcept {
    std::lock_guard lifecycle(lifecycle_mutex_);
    if (closed_.exchange(true, std::memory_order_acq_rel)) return;
    admission_open_.store(false, std::memory_order_release);
    queue_.close();
    {
        std::unique_lock producer_lock(producer_mutex_);
        producers_idle_.wait(producer_lock, [this] {
            return active_producers_.load(std::memory_order_acquire) == 0;
        });
    }
    stop_requested_.store(true, std::memory_order_release);
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
    writer_.reset();
}

bool AsyncInterpretationDeliveryFileSink::ready() const noexcept {
    return !failed() && !closed_.load(std::memory_order_acquire) &&
           admission_open_.load(std::memory_order_acquire) &&
           running_.load(std::memory_order_acquire) && queue_.ready();
}

std::size_t AsyncInterpretationDeliveryFileSink::queued_records()
    const noexcept {
    return queue_.queued_records();
}

std::size_t AsyncInterpretationDeliveryFileSink::queue_capacity()
    const noexcept {
    return queue_.queue_capacity();
}

std::uint64_t AsyncInterpretationDeliveryFileSink::rejection_count()
    const noexcept {
    return queue_.rejection_count();
}

bool AsyncInterpretationDeliveryFileSink::failed() const noexcept {
    return failed_.load(std::memory_order_acquire);
}

std::uint64_t AsyncInterpretationDeliveryFileSink::persisted_records()
    const noexcept {
    return persisted_records_.load(std::memory_order_acquire);
}

std::uint64_t AsyncInterpretationDeliveryFileSink::current_segment_records()
    const noexcept {
    return current_segment_records_.load(std::memory_order_acquire);
}

std::uint64_t
AsyncInterpretationDeliveryFileSink::current_segment_committed_bytes()
    const noexcept {
    return current_segment_committed_bytes_.load(std::memory_order_acquire);
}

std::uint64_t AsyncInterpretationDeliveryFileSink::rotation_failure_count()
    const noexcept {
    return rotation_failures_.load(std::memory_order_relaxed);
}

std::uint64_t AsyncInterpretationDeliveryFileSink::rotation_success_count()
    const noexcept {
    return rotation_successes_.load(std::memory_order_relaxed);
}

bool AsyncInterpretationDeliveryFileSink::transaction_active()
    const noexcept {
    return queue_.transaction_active();
}

std::uint64_t AsyncInterpretationDeliveryFileSink::segment_catalog_segments()
    const noexcept {
    return segment_catalog_segments_.load(std::memory_order_acquire);
}

std::uint64_t
AsyncInterpretationDeliveryFileSink::segment_catalog_capacity_remaining()
    const noexcept {
    const auto capacity =
        segment_catalog_capacity_.load(std::memory_order_acquire);
    const auto segments = segment_catalog_segments();
    return capacity > segments ? capacity - segments : 0;
}

std::uint64_t AsyncInterpretationDeliveryFileSink::failure_count()
    const noexcept {
    return write_failures_.load(std::memory_order_relaxed);
}

std::uint64_t AsyncInterpretationDeliveryFileSink::producer_wait_count()
    const noexcept {
    return queue_.status().producer_waits;
}

std::uint64_t AsyncInterpretationDeliveryFileSink::producer_timeout_count()
    const noexcept {
    return queue_.status().producer_timeouts;
}

bool AsyncInterpretationDeliveryFileSink::resume_rotation_worker() noexcept {
    stop_requested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    try {
        worker_ = std::thread([this] { run(); });
    } catch (...) {
        running_.store(false, std::memory_order_release);
        failed_.store(true, std::memory_order_release);
        queue_.fail();
        return false;
    }
    admission_open_.store(true, std::memory_order_release);
    return true;
}

AsyncDeliveryRotationStatus
AsyncInterpretationDeliveryFileSink::quiesce_rotation_worker(
    std::uint32_t admission_timeout_ms,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    admission_open_.store(false, std::memory_order_release);
    {
        std::unique_lock producer_lock(producer_mutex_);
        const bool idle = producers_idle_.wait_for(
            producer_lock, std::chrono::milliseconds(admission_timeout_ms),
            [this] {
                return active_producers_.load(
                           std::memory_order_acquire) == 0;
            });
        if (!idle) {
            admission_open_.store(true, std::memory_order_release);
            return AsyncDeliveryRotationStatus::AdmissionTimeout;
        }
    }
    if (queue_.transaction_active()) {
        admission_open_.store(true, std::memory_order_release);
        return AsyncDeliveryRotationStatus::TransactionActive;
    }
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryAsyncAdmissionClosed);

    stop_requested_.store(true, std::memory_order_release);
    wake_.notify_one();
    if (worker_.joinable()) worker_.join();
    if (failed() || running_.load(std::memory_order_acquire))
        return AsyncDeliveryRotationStatus::DrainFailed;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryAsyncWorkerDrained);
    return AsyncDeliveryRotationStatus::Rotated;
}

AsyncDeliveryRotationStatus
AsyncInterpretationDeliveryFileSink::release_rotation_writer(
    core::IPersistenceBoundaryObserver* observer) noexcept {
    if (!writer_ || writer_->transaction_active()) {
        failed_.store(true, std::memory_order_release);
        queue_.fail();
        return AsyncDeliveryRotationStatus::DrainFailed;
    }
    if (writer_->committed_bytes() == 0) {
        return resume_rotation_worker()
            ? AsyncDeliveryRotationStatus::ActiveSegmentEmpty
            : AsyncDeliveryRotationStatus::SuccessorReopenFailed;
    }
    persisted_base_ = persisted_records_.load(std::memory_order_acquire);
    writer_.reset();
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryAsyncWriterReleased);
    return AsyncDeliveryRotationStatus::Rotated;
}

bool AsyncInterpretationDeliveryFileSink::reopen_rotation_successor(
    const std::string& path, std::uint64_t catalog_segments,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    try {
        writer_ = std::make_unique<InterpretationDeliveryFileWriter>(
            path, config_.file, config_.sync_mode, false, config_.observer);
    } catch (...) {
        writer_.reset();
    }
    if (!writer_ || !writer_->is_open() ||
        writer_->committed_bytes() != 0 || writer_->records_written() != 0) {
        failed_.store(true, std::memory_order_release);
        queue_.fail();
        return false;
    }
    config_.path = path;
    current_segment_records_.store(0, std::memory_order_release);
    current_segment_committed_bytes_.store(0, std::memory_order_release);
    segment_catalog_segments_.store(
        catalog_segments, std::memory_order_release);
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryAsyncSuccessorReopened);
    if (!resume_rotation_worker()) return false;
    if (observer)
        observer->reached(
            core::PersistenceBoundary::DeliveryAsyncWorkerRestarted);
    return true;
}

AsyncDeliveryRotationResult
AsyncInterpretationDeliveryFileSink::rotate_segment(
    const std::string& delivery_base_path,
    const std::string& catalog_path,
    std::size_t retention_count,
    DeliverySegmentCatalogCodecLimits limits,
    std::uint32_t admission_timeout_ms,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    AsyncDeliveryRotationResult result;
    try {
        std::lock_guard lifecycle(lifecycle_mutex_);
        if (closed_.load(std::memory_order_acquire) || failed() ||
            !running_.load(std::memory_order_acquire))
            return result;
        limits.delivery.file = config_.file;
        const auto authority =
            InterpretationDeliverySegmentCatalogFile::restore_identity(
                catalog_path, limits);
        if (!authority || authority->catalog.segments.empty() ||
            admission_timeout_ms == 0) {
            result.status =
                AsyncDeliveryRotationStatus::ConfigurationMismatch;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }
        const auto catalog_capacity =
            InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
                limits);
        const auto catalog_segments = authority->catalog.segments.size();
        segment_catalog_capacity_.store(
            catalog_capacity, std::memory_order_release);
        segment_catalog_segments_.store(
            catalog_segments, std::memory_order_release);
        if (catalog_segments >= catalog_capacity) {
            result.status =
                AsyncDeliveryRotationStatus::CatalogCapacityExhausted;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }
        const auto expected_path =
            SegmentedInterpretationDelivery::segment_path(
                delivery_base_path,
                authority->catalog.segments.back().segment_index);
        if (!expected_path ||
            std::filesystem::path(*expected_path).lexically_normal() !=
                std::filesystem::path(config_.path).lexically_normal()) {
            result.status =
                AsyncDeliveryRotationStatus::ConfigurationMismatch;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }

        result.status = quiesce_rotation_worker(
            admission_timeout_ms, observer);
        if (result.status != AsyncDeliveryRotationStatus::Rotated) {
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }
        result.status = release_rotation_writer(observer);
        if (result.status != AsyncDeliveryRotationStatus::Rotated) {
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }

        result.storage = InterpretationDeliverySegmentRotation::rotate(
            delivery_base_path, catalog_path, retention_count, limits,
            observer);
        if (!result.storage) {
            result.status =
                AsyncDeliveryRotationStatus::StorageRotationFailed;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            failed_.store(true, std::memory_order_release);
            queue_.fail();
            return result;
        }

        if (!reopen_rotation_successor(
                result.storage.successor_path, catalog_segments + 1,
                observer)) {
            result.status =
                AsyncDeliveryRotationStatus::SuccessorReopenFailed;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }
        rotation_successes_.fetch_add(1, std::memory_order_relaxed);
        result.status = AsyncDeliveryRotationStatus::Rotated;
        return result;
    } catch (...) {
        rotation_failures_.fetch_add(1, std::memory_order_relaxed);
        failed_.store(true, std::memory_order_release);
        queue_.fail();
        result.status = AsyncDeliveryRotationStatus::StorageRotationFailed;
        return result;
    }
}

AsyncDeliveryChainRotationResult
AsyncInterpretationDeliveryFileSink::rotate_chained_segment(
    const std::string& delivery_base_path,
    const std::string& catalog_base_path,
    const std::string& chain_path,
    std::size_t chain_retention_count,
    DeliveryCatalogChainVerificationLimits limits,
    std::uint32_t admission_timeout_ms,
    core::IPersistenceBoundaryObserver* observer) noexcept {
    AsyncDeliveryChainRotationResult result;
    try {
        std::lock_guard lifecycle(lifecycle_mutex_);
        if (closed_.load(std::memory_order_acquire) || failed() ||
            !running_.load(std::memory_order_acquire))
            return result;
        if (admission_timeout_ms == 0) {
            result.status =
                AsyncDeliveryRotationStatus::ConfigurationMismatch;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }
        limits.catalog.delivery.file = config_.file;

        const auto chain =
            InterpretationDeliveryCatalogChainFile::restore_identity(
                chain_path, limits.chain);
        const auto active_catalog_path = chain
            ? InterpretationDeliveryCatalogChainAuthority::
                  catalog_artifact_path(
                      catalog_base_path,
                      chain->chain.active_epoch_index,
                      chain->chain.active_catalog_generation)
            : std::nullopt;
        const auto active_catalog = active_catalog_path
            ? InterpretationDeliverySegmentCatalogFile::restore_identity(
                  *active_catalog_path, limits.catalog)
            : std::nullopt;
        const auto catalog_capacity =
            InterpretationDeliverySegmentCatalogCodec::maximum_segment_count(
                limits.catalog);
        const auto catalog_segments = active_catalog
            ? active_catalog->catalog.segments.size()
            : 0;
        const auto expected_path = active_catalog &&
                !active_catalog->catalog.segments.empty()
            ? SegmentedInterpretationDelivery::segment_path(
                  delivery_base_path,
                  active_catalog->catalog.segments.back().segment_index)
            : std::nullopt;
        if (!chain || !active_catalog || !expected_path ||
            active_catalog->catalog.generation !=
                chain->chain.active_catalog_generation ||
            active_catalog->artifact_digest !=
                chain->chain.active_catalog_digest ||
            catalog_segments != chain->chain.active_segment_count ||
            catalog_segments == 0 || catalog_segments > catalog_capacity ||
            active_catalog->catalog.segments.back().state !=
                DeliverySegmentState::Active ||
            std::filesystem::path(*expected_path).lexically_normal() !=
                std::filesystem::path(config_.path).lexically_normal()) {
            result.status =
                AsyncDeliveryRotationStatus::ConfigurationMismatch;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }
        segment_catalog_capacity_.store(
            catalog_capacity, std::memory_order_release);
        segment_catalog_segments_.store(
            catalog_segments, std::memory_order_release);

        result.status = quiesce_rotation_worker(
            admission_timeout_ms, observer);
        if (result.status != AsyncDeliveryRotationStatus::Rotated) {
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }

        result.status = release_rotation_writer(observer);
        if (result.status != AsyncDeliveryRotationStatus::Rotated) {
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }

        if (catalog_segments < catalog_capacity) {
            const auto rotation =
                InterpretationDeliveryCatalogChainRotationTransaction::
                    execute(
                        delivery_base_path, catalog_base_path, chain_path,
                        chain_retention_count, limits, observer);
            if (rotation) {
                result.kind =
                    AsyncDeliveryChainRotationKind::WithinEpoch;
                result.published_chain = rotation.published_chain;
                result.published_catalog = rotation.published_catalog;
                result.successor_path = rotation.successor_segment_path;
            }
        } else {
            const auto transition =
                InterpretationDeliveryCatalogEpochTransaction::execute(
                    delivery_base_path, catalog_base_path, chain_path,
                    chain_retention_count, limits, observer);
            if (transition) {
                result.kind =
                    AsyncDeliveryChainRotationKind::EpochTransition;
                result.published_chain = transition.published_chain;
                result.published_catalog = transition.next_active_catalog;
                result.successor_path = transition.successor_segment_path;
            }
        }
        if (!result.kind || !result.published_chain ||
            !result.published_catalog || result.successor_path.empty()) {
            result.status =
                AsyncDeliveryRotationStatus::StorageRotationFailed;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            failed_.store(true, std::memory_order_release);
            queue_.fail();
            return result;
        }

        if (!reopen_rotation_successor(
                result.successor_path,
                result.published_catalog->catalog.segments.size(),
                observer)) {
            result.status =
                AsyncDeliveryRotationStatus::SuccessorReopenFailed;
            rotation_failures_.fetch_add(1, std::memory_order_relaxed);
            return result;
        }
        rotation_successes_.fetch_add(1, std::memory_order_relaxed);
        result.status = AsyncDeliveryRotationStatus::Rotated;
        return result;
    } catch (...) {
        rotation_failures_.fetch_add(1, std::memory_order_relaxed);
        failed_.store(true, std::memory_order_release);
        queue_.fail();
        result.status = AsyncDeliveryRotationStatus::StorageRotationFailed;
        return result;
    }
}

AsyncDeliveryFileStatus AsyncInterpretationDeliveryFileSink::status()
    const noexcept {
    return {
        queue_.status(),
        persisted_records(),
        current_segment_records(),
        current_segment_committed_bytes(),
        failure_count(),
        rotation_success_count(),
        rotation_failure_count(),
        segment_catalog_segments(),
        segment_catalog_capacity_remaining(),
        repaired_incomplete_tail_,
        admission_open_.load(std::memory_order_acquire),
        running_.load(std::memory_order_acquire),
        failed(),
        closed_.load(std::memory_order_acquire),
    };
}

}  // namespace core::interpretation
