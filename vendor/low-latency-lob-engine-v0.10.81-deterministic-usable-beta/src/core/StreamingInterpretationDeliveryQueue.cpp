#include "core/StreamingInterpretationDeliveryQueue.h"

#include <chrono>
#include <limits>
#include <stdexcept>

namespace core::interpretation {

StreamingInterpretationDeliveryQueue::StreamingInterpretationDeliveryQueue()
    : StreamingInterpretationDeliveryQueue(Config{}) {}

StreamingInterpretationDeliveryQueue::StreamingInterpretationDeliveryQueue(
    Config config)
    : config_(config), slots_(config.capacity + 1) {
    if (config.capacity == 0 ||
        config.capacity == std::numeric_limits<std::size_t>::max() ||
        config.maximum_transaction_records < 2)
        throw std::invalid_argument("invalid streaming delivery queue limits");
}

std::uint64_t StreamingInterpretationDeliveryQueue::next_transaction_id()
    noexcept {
    const auto result = next_transaction_id_++;
    if (next_transaction_id_ == 0) next_transaction_id_ = 1;
    return result == 0 ? next_transaction_id_++ : result;
}

void StreamingInterpretationDeliveryQueue::reject(bool timeout) noexcept {
    rejections_.fetch_add(1, std::memory_order_relaxed);
    if (timeout) producer_timeouts_.fetch_add(1, std::memory_order_relaxed);
}

void StreamingInterpretationDeliveryQueue::update_high_watermark(
    std::size_t value) noexcept {
    auto observed = high_watermark_.load(std::memory_order_relaxed);
    while (observed < value &&
           !high_watermark_.compare_exchange_weak(
               observed, value, std::memory_order_relaxed,
               std::memory_order_relaxed)) {}
}

bool StreamingInterpretationDeliveryQueue::publish(
    const StreamingDeliveryCommand& command, bool control) noexcept {
    try {
        const auto limit = config_.capacity + (control ? 1u : 0u);
        auto writable = [&] {
            const auto head = head_.load(std::memory_order_relaxed);
            const auto tail = tail_.load(std::memory_order_acquire);
            return head - tail < limit;
        };
        if (!writable()) {
            if (control) {
                failed_.store(true, std::memory_order_release);
                reject();
                space_available_.notify_all();
                return false;
            }
            if (config_.producer_wait_ms == 0) {
                reject(true);
                return false;
            }
            producer_waits_.fetch_add(1, std::memory_order_relaxed);
            producer_waiters_.fetch_add(1, std::memory_order_acq_rel);
            std::unique_lock lock(space_mutex_);
            const bool available = space_available_.wait_for(
                    lock, std::chrono::milliseconds(
                              config_.producer_wait_ms), [&] {
                        return closed_.load(std::memory_order_acquire) ||
                               failed_.load(std::memory_order_acquire) ||
                               writable();
                    });
            producer_waiters_.fetch_sub(1, std::memory_order_acq_rel);
            if (!available || !writable()) {
                reject(true);
                return false;
            }
        }
        if (closed_.load(std::memory_order_acquire) ||
            failed_.load(std::memory_order_acquire)) {
            reject();
            return false;
        }
        const auto head = head_.load(std::memory_order_relaxed);
        slots_[static_cast<std::size_t>(head % slots_.size())] = command;
        head_.store(head + 1, std::memory_order_release);
        update_high_watermark(static_cast<std::size_t>(
            head + 1 - tail_.load(std::memory_order_acquire)));
        if (control)
            abort_commands_.fetch_add(1, std::memory_order_relaxed);
        else
            records_enqueued_.fetch_add(1, std::memory_order_relaxed);
        return true;
    } catch (...) {
        failed_.store(true, std::memory_order_release);
        reject();
        space_available_.notify_all();
        return false;
    }
}

bool StreamingInterpretationDeliveryQueue::begin_transaction(
    Transaction transaction, std::size_t advertised_records,
    InterpretationDeliveryRecord record) noexcept {
    if (closed_.load(std::memory_order_acquire) ||
        failed_.load(std::memory_order_acquire) ||
        transaction_ != Transaction::None || advertised_records < 2 ||
        advertised_records > config_.maximum_transaction_records) {
        reject();
        return false;
    }
    const auto id = next_transaction_id();
    record.transaction_id = id;
    StreamingDeliveryCommand command{};
    command.record = record;
    command.transaction_id = id;
    if (!publish(command, false)) return false;
    transaction_ = transaction;
    transaction_active_.store(true, std::memory_order_release);
    transaction_id_ = id;
    expected_transaction_records_ = advertised_records;
    transaction_records_ = 1;
    return true;
}

bool StreamingInterpretationDeliveryQueue::begin_snapshot(
    const InterpretationSnapshotHeader& header) noexcept {
    const auto instruments = static_cast<std::uint64_t>(header.instrument_count);
    if (header.active_order_count >
        std::numeric_limits<std::uint64_t>::max() - instruments - 2) {
        reject();
        return false;
    }
    const auto total = instruments + header.active_order_count + 2;
    if (total > std::numeric_limits<std::size_t>::max()) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotBegin;
    record.snapshot_header = header;
    return begin_transaction(
        Transaction::Snapshot, static_cast<std::size_t>(total), record);
}

bool StreamingInterpretationDeliveryQueue::begin_replay(
    const InterpretationControlResponse& response) noexcept {
    if (response.replay_frame_count >
        std::numeric_limits<std::uint64_t>::max() - 2) {
        reject();
        return false;
    }
    const auto total = response.replay_frame_count + 2;
    if (total > std::numeric_limits<std::size_t>::max()) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::ReplayBegin;
    record.replay_header = response;
    return begin_transaction(
        Transaction::Replay, static_cast<std::size_t>(total), record);
}

bool StreamingInterpretationDeliveryQueue::stage(
    InterpretationDeliveryRecord record) noexcept {
    if (transaction_ == Transaction::None ||
        transaction_records_ + 1 >= expected_transaction_records_) {
        reject();
        return false;
    }
    record.transaction_id = transaction_id_;
    StreamingDeliveryCommand command{};
    command.record = record;
    command.transaction_id = transaction_id_;
    if (!publish(command, false)) return false;
    ++transaction_records_;
    return true;
}

bool StreamingInterpretationDeliveryQueue::snapshot_instrument(
    const InterpretationInstrument& instrument) noexcept {
    if (transaction_ != Transaction::Snapshot) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotInstrument;
    record.instrument = instrument;
    return stage(record);
}

bool StreamingInterpretationDeliveryQueue::snapshot_order(
    const InterpretationOrder& order) noexcept {
    if (transaction_ != Transaction::Snapshot) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::SnapshotOrder;
    record.order = order;
    return stage(record);
}

bool StreamingInterpretationDeliveryQueue::replay_event(
    const InterpretationEvent& event) noexcept {
    if (transaction_ != Transaction::Replay) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::ReplayEvent;
    record.event = event;
    return stage(record);
}

bool StreamingInterpretationDeliveryQueue::commit(
    Transaction transaction, DeliveryRecordType type) noexcept {
    if (transaction_ != transaction ||
        transaction_records_ + 1 != expected_transaction_records_) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = type;
    record.transaction_id = transaction_id_;
    StreamingDeliveryCommand command{};
    command.record = record;
    command.transaction_id = transaction_id_;
    if (!publish(command, false)) return false;
    transaction_ = Transaction::None;
    transaction_active_.store(false, std::memory_order_release);
    transaction_id_ = 0;
    expected_transaction_records_ = 0;
    transaction_records_ = 0;
    transactions_committed_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool StreamingInterpretationDeliveryQueue::commit_snapshot() noexcept {
    return commit(Transaction::Snapshot, DeliveryRecordType::SnapshotCommit);
}

bool StreamingInterpretationDeliveryQueue::commit_replay() noexcept {
    return commit(Transaction::Replay, DeliveryRecordType::ReplayCommit);
}

void StreamingInterpretationDeliveryQueue::abort(
    Transaction transaction) noexcept {
    if (transaction_ != transaction) return;
    StreamingDeliveryCommand command{};
    command.type = StreamingDeliveryCommandType::AbortTransaction;
    command.transaction_id = transaction_id_;
    if (!publish(command, true)) {
        fail();
        return;
    }
    transaction_ = Transaction::None;
    transaction_active_.store(false, std::memory_order_release);
    transaction_id_ = 0;
    expected_transaction_records_ = 0;
    transaction_records_ = 0;
    transactions_aborted_.fetch_add(1, std::memory_order_relaxed);
}

void StreamingInterpretationDeliveryQueue::abort_snapshot() noexcept {
    abort(Transaction::Snapshot);
}

void StreamingInterpretationDeliveryQueue::abort_replay() noexcept {
    abort(Transaction::Replay);
}

bool StreamingInterpretationDeliveryQueue::live_event(
    const InterpretationEvent& event) noexcept {
    if (transaction_ != Transaction::None) {
        reject();
        return false;
    }
    StreamingDeliveryCommand command{};
    command.record.type = DeliveryRecordType::LiveEvent;
    command.record.event = event;
    return publish(command, false);
}

bool StreamingInterpretationDeliveryQueue::try_pop(
    StreamingDeliveryCommand& command) noexcept {
    const auto tail = tail_.load(std::memory_order_relaxed);
    const auto head = head_.load(std::memory_order_acquire);
    if (tail == head) return false;
    command = slots_[static_cast<std::size_t>(tail % slots_.size())];
    if (producer_waiters_.load(std::memory_order_acquire) != 0) {
        std::lock_guard lock(space_mutex_);
        tail_.store(tail + 1, std::memory_order_release);
    } else {
        tail_.store(tail + 1, std::memory_order_release);
    }
    if (command.type == StreamingDeliveryCommandType::Record)
        records_dequeued_.fetch_add(1, std::memory_order_relaxed);
    space_available_.notify_one();
    return true;
}

void StreamingInterpretationDeliveryQueue::close() noexcept {
    closed_.store(true, std::memory_order_release);
    space_available_.notify_all();
}

void StreamingInterpretationDeliveryQueue::fail() noexcept {
    failed_.store(true, std::memory_order_release);
    space_available_.notify_all();
}

bool StreamingInterpretationDeliveryQueue::ready() const noexcept {
    if (closed_.load(std::memory_order_acquire) ||
        failed_.load(std::memory_order_acquire)) return false;
    const auto head = head_.load(std::memory_order_acquire);
    const auto tail = tail_.load(std::memory_order_acquire);
    return head - tail < config_.capacity;
}

std::size_t StreamingInterpretationDeliveryQueue::queued_records()
    const noexcept {
    const auto head = head_.load(std::memory_order_acquire);
    const auto tail = tail_.load(std::memory_order_acquire);
    return static_cast<std::size_t>(head - tail);
}

std::size_t StreamingInterpretationDeliveryQueue::queue_capacity()
    const noexcept {
    return config_.capacity;
}

std::uint64_t StreamingInterpretationDeliveryQueue::rejection_count()
    const noexcept {
    return rejections_.load(std::memory_order_relaxed);
}

bool StreamingInterpretationDeliveryQueue::failed() const noexcept {
    return failed_.load(std::memory_order_acquire);
}

bool StreamingInterpretationDeliveryQueue::transaction_active()
    const noexcept {
    return transaction_active_.load(std::memory_order_acquire);
}

StreamingDeliveryQueueStatus StreamingInterpretationDeliveryQueue::status()
    const noexcept {
    return {
        config_.capacity,
        queued_records(),
        high_watermark_.load(std::memory_order_relaxed),
        records_enqueued_.load(std::memory_order_relaxed),
        records_dequeued_.load(std::memory_order_relaxed),
        abort_commands_.load(std::memory_order_relaxed),
        transactions_committed_.load(std::memory_order_relaxed),
        transactions_aborted_.load(std::memory_order_relaxed),
        producer_waits_.load(std::memory_order_relaxed),
        producer_timeouts_.load(std::memory_order_relaxed),
        rejections_.load(std::memory_order_relaxed),
        failed(),
        closed_.load(std::memory_order_acquire),
    };
}

}  // namespace core::interpretation
