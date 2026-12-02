#include "core/BoundedInterpretationDeliveryQueue.h"

#include <limits>
#include <stdexcept>

namespace core::interpretation {

BoundedInterpretationDeliveryQueue::BoundedInterpretationDeliveryQueue()
    : BoundedInterpretationDeliveryQueue(Config{}) {}

BoundedInterpretationDeliveryQueue::BoundedInterpretationDeliveryQueue(
    Config config)
    : config_(config), slots_(config.capacity) {
    if (config_.capacity == 0 ||
        config_.maximum_transaction_records < 2 ||
        config_.maximum_transaction_records > config_.capacity) {
        throw std::invalid_argument("invalid bounded delivery queue limits");
    }
    staging_.reserve(config_.maximum_transaction_records);
}

std::uint64_t BoundedInterpretationDeliveryQueue::next_transaction_id()
    noexcept {
    const auto result = next_transaction_id_++;
    if (next_transaction_id_ == 0) next_transaction_id_ = 1;
    return result == 0 ? next_transaction_id_++ : result;
}

void BoundedInterpretationDeliveryQueue::reject() noexcept {
    rejections_.fetch_add(1, std::memory_order_relaxed);
}

bool BoundedInterpretationDeliveryQueue::begin_transaction(
    Transaction transaction, std::size_t advertised_records,
    InterpretationDeliveryRecord record) noexcept {
    if (closed_.load(std::memory_order_acquire) ||
        failed_.load(std::memory_order_acquire) ||
        transaction_ != Transaction::None ||
        advertised_records < 2 ||
        advertised_records > config_.maximum_transaction_records) {
        reject();
        return false;
    }
    staging_.clear();
    transaction_ = transaction;
    transaction_id_ = next_transaction_id();
    expected_transaction_records_ = advertised_records;
    record.transaction_id = transaction_id_;
    staging_.push_back(record);
    return true;
}

bool BoundedInterpretationDeliveryQueue::begin_snapshot(
    const InterpretationSnapshotHeader& header) noexcept {
    const auto instruments = static_cast<std::uint64_t>(
        header.instrument_count);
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

bool BoundedInterpretationDeliveryQueue::stage(
    InterpretationDeliveryRecord record) noexcept {
    if (closed_.load(std::memory_order_acquire) ||
        failed_.load(std::memory_order_acquire) ||
        transaction_ == Transaction::None ||
        staging_.size() >= config_.maximum_transaction_records ||
        staging_.size() + 1 >= expected_transaction_records_) {
        reject();
        return false;
    }
    record.transaction_id = transaction_id_;
    staging_.push_back(record);
    return true;
}

bool BoundedInterpretationDeliveryQueue::snapshot_instrument(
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

bool BoundedInterpretationDeliveryQueue::snapshot_order(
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

bool BoundedInterpretationDeliveryQueue::begin_replay(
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

bool BoundedInterpretationDeliveryQueue::replay_event(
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

void BoundedInterpretationDeliveryQueue::update_high_watermark(
    std::size_t value) noexcept {
    auto observed = high_watermark_.load(std::memory_order_relaxed);
    while (observed < value &&
           !high_watermark_.compare_exchange_weak(
               observed, value, std::memory_order_relaxed,
               std::memory_order_relaxed)) {}
}

bool BoundedInterpretationDeliveryQueue::publish_staged() noexcept {
    const auto head = head_.load(std::memory_order_relaxed);
    const auto tail = tail_.load(std::memory_order_acquire);
    const auto occupied = head - tail;
    if (occupied > config_.capacity ||
        staging_.size() > config_.capacity -
            static_cast<std::size_t>(occupied)) {
        reject();
        return false;
    }
    for (std::size_t index = 0; index < staging_.size(); ++index) {
        slots_[static_cast<std::size_t>(
            (head + index) % config_.capacity)] = staging_[index];
    }
    head_.store(head + staging_.size(), std::memory_order_release);
    records_enqueued_.fetch_add(staging_.size(), std::memory_order_relaxed);
    update_high_watermark(
        static_cast<std::size_t>(occupied) + staging_.size());
    return true;
}

bool BoundedInterpretationDeliveryQueue::commit(
    Transaction transaction, DeliveryRecordType commit_type) noexcept {
    if (closed_.load(std::memory_order_acquire) ||
        failed_.load(std::memory_order_acquire) ||
        transaction_ != transaction) {
        reject();
        return false;
    }
    if (staging_.size() + 1 != expected_transaction_records_) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = commit_type;
    record.transaction_id = transaction_id_;
    staging_.push_back(record);
    if (!publish_staged()) return false;
    staging_.clear();
    transaction_ = Transaction::None;
    transaction_id_ = 0;
    expected_transaction_records_ = 0;
    transactions_committed_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool BoundedInterpretationDeliveryQueue::commit_snapshot() noexcept {
    return commit(Transaction::Snapshot, DeliveryRecordType::SnapshotCommit);
}

bool BoundedInterpretationDeliveryQueue::commit_replay() noexcept {
    return commit(Transaction::Replay, DeliveryRecordType::ReplayCommit);
}

void BoundedInterpretationDeliveryQueue::abort(Transaction transaction) noexcept {
    if (transaction_ != transaction) return;
    staging_.clear();
    transaction_ = Transaction::None;
    transaction_id_ = 0;
    expected_transaction_records_ = 0;
    transactions_aborted_.fetch_add(1, std::memory_order_relaxed);
}

void BoundedInterpretationDeliveryQueue::abort_snapshot() noexcept {
    abort(Transaction::Snapshot);
}

void BoundedInterpretationDeliveryQueue::abort_replay() noexcept {
    abort(Transaction::Replay);
}

bool BoundedInterpretationDeliveryQueue::publish_one(
    const InterpretationDeliveryRecord& record) noexcept {
    const auto head = head_.load(std::memory_order_relaxed);
    const auto tail = tail_.load(std::memory_order_acquire);
    const auto occupied = head - tail;
    if (occupied >= config_.capacity) {
        reject();
        return false;
    }
    slots_[static_cast<std::size_t>(head % config_.capacity)] = record;
    head_.store(head + 1, std::memory_order_release);
    records_enqueued_.fetch_add(1, std::memory_order_relaxed);
    update_high_watermark(static_cast<std::size_t>(occupied) + 1);
    return true;
}

bool BoundedInterpretationDeliveryQueue::live_event(
    const InterpretationEvent& event) noexcept {
    if (closed_.load(std::memory_order_acquire) ||
        failed_.load(std::memory_order_acquire) ||
        transaction_ != Transaction::None) {
        reject();
        return false;
    }
    InterpretationDeliveryRecord record{};
    record.type = DeliveryRecordType::LiveEvent;
    record.event = event;
    return publish_one(record);
}

bool BoundedInterpretationDeliveryQueue::try_pop(
    InterpretationDeliveryRecord& record) noexcept {
    const auto tail = tail_.load(std::memory_order_relaxed);
    const auto head = head_.load(std::memory_order_acquire);
    if (tail == head) return false;
    record = slots_[static_cast<std::size_t>(tail % config_.capacity)];
    tail_.store(tail + 1, std::memory_order_release);
    records_dequeued_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

std::size_t BoundedInterpretationDeliveryQueue::queued_records()
    const noexcept {
    const auto tail = tail_.load(std::memory_order_acquire);
    const auto head = head_.load(std::memory_order_acquire);
    if (head < tail) return 0;
    const auto occupied = head - tail;
    return occupied > config_.capacity
        ? config_.capacity
        : static_cast<std::size_t>(occupied);
}

bool BoundedInterpretationDeliveryQueue::ready() const noexcept {
    return !closed_.load(std::memory_order_acquire) &&
           !failed_.load(std::memory_order_acquire) &&
           queued_records() < config_.capacity;
}

std::size_t BoundedInterpretationDeliveryQueue::queue_capacity()
    const noexcept {
    return config_.capacity;
}

std::uint64_t BoundedInterpretationDeliveryQueue::rejection_count()
    const noexcept {
    return rejections_.load(std::memory_order_relaxed);
}

bool BoundedInterpretationDeliveryQueue::failed() const noexcept {
    return failed_.load(std::memory_order_acquire);
}

BoundedDeliveryQueueStatus BoundedInterpretationDeliveryQueue::status()
    const noexcept {
    return {
        config_.capacity,
        queued_records(),
        high_watermark_.load(std::memory_order_relaxed),
        records_enqueued_.load(std::memory_order_relaxed),
        records_dequeued_.load(std::memory_order_relaxed),
        transactions_committed_.load(std::memory_order_relaxed),
        transactions_aborted_.load(std::memory_order_relaxed),
        rejections_.load(std::memory_order_relaxed),
        failed_.load(std::memory_order_acquire),
        closed_.load(std::memory_order_acquire),
    };
}

void BoundedInterpretationDeliveryQueue::fail() noexcept {
    failed_.store(true, std::memory_order_release);
}

void BoundedInterpretationDeliveryQueue::close() noexcept {
    if (closed_.exchange(true, std::memory_order_acq_rel)) return;
    if (transaction_ == Transaction::Snapshot) abort_snapshot();
    else if (transaction_ == Transaction::Replay) abort_replay();
}

}  // namespace core::interpretation
