#ifndef NET_SEQUENCE_TRACKER_H
#define NET_SEQUENCE_TRACKER_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/MethodTrace.h"
#include "net/BoundedMessageBuffer.h"

namespace net {

enum class SequenceEvent : std::uint8_t {
    IN_ORDER,
    DUPLICATE,
    CONTROL_IN_ORDER,
    CONTROL_STALE,
    GAP_DETECTED,
    GAP_RECOVERED,
    RECOVERY_PENDING,
    RECOVERY_FAILED,
    BUFFER_CAPACITY_EXHAUSTED,
    SESSION_QUARANTINED,
    SESSION_CLOSED,
    SESSION_CAPACITY_EXHAUSTED,
};

enum class SessionSequenceState : std::uint8_t {
    Uninitialized,
    Active,
    Recovering,
    Compromised,
    Quarantined,
    Closed,
};

enum class RecoveryFailure : std::uint8_t {
    None,
    ProviderFailure,
    MissingDeliveryHandler,
    MessageCapacityExceeded,
    ByteCapacityExceeded,
    InvalidPayload,
    UnexpectedSequence,
    IncompleteRange,
    DeliveryRejected,
    DeliveryException,
    ConflictingBufferedMessage,
};

enum class RecoveryFailureMode : std::uint8_t {
    ContinueCompromised,
    Quarantine,
};

struct RecoveryLimits final {
    std::uint64_t max_messages = 65'536;
    std::size_t max_bytes = 16u * 1024u * 1024u;
};

using ReplayMessageHandler = std::function<bool(std::uint64_t sequence,
                                                const std::uint8_t* data,
                                                std::uint16_t length)>;

// Recovery providers are synchronous at this boundary. The supplied handler
// may only be invoked during request_replay(); SequenceTracker copies each
// payload into bounded staging before the provider returns.
class IGapRecoveryClient {
public:
    virtual ~IGapRecoveryClient() = default;

    virtual bool request_replay(std::string_view session,
                                std::uint64_t from_seq,
                                std::uint64_t count,
                                const ReplayMessageHandler& handler) = 0;
};

class NullGapRecoveryClient final : public IGapRecoveryClient {
public:
    bool request_replay(std::string_view session, std::uint64_t from_seq,
                        std::uint64_t count,
                        const ReplayMessageHandler&) override {
        ++calls_;
        last_session_.assign(session);
        last_from_seq_ = from_seq;
        last_count_ = count;
        return false;
    }

    [[nodiscard]] std::uint64_t calls() const noexcept { return calls_; }
    [[nodiscard]] std::string_view last_session() const noexcept {
        return last_session_;
    }
    [[nodiscard]] std::uint64_t last_from_sequence() const noexcept {
        return last_from_seq_;
    }
    [[nodiscard]] std::uint64_t last_count() const noexcept {
        return last_count_;
    }

private:
    std::uint64_t calls_ = 0;
    std::string last_session_;
    std::uint64_t last_from_seq_ = 0;
    std::uint64_t last_count_ = 0;
};

class SequenceTracker final {
public:
    struct Stats final {
        std::uint64_t gaps = 0;
        std::uint64_t messages_lost = 0;
        std::uint64_t duplicates = 0;
        std::uint64_t in_order = 0;
        std::uint64_t recovery_attempts = 0;
        std::uint64_t recovery_failures = 0;
        std::uint64_t recovered_gaps = 0;
        std::uint64_t recovered_messages = 0;
        std::uint64_t recovered_bytes = 0;
        std::uint64_t live_messages_buffered = 0;
        std::uint64_t live_bytes_buffered = 0;
        std::uint64_t buffered_duplicates = 0;
        std::uint64_t buffered_messages_drained = 0;
        std::uint64_t buffer_capacity_failures = 0;
        std::uint64_t controls_in_order = 0;
        std::uint64_t controls_stale = 0;
        std::uint64_t control_gaps = 0;
    };

    explicit SequenceTracker(
        IGapRecoveryClient& recovery,
        RecoveryLimits limits = {},
        RecoveryFailureMode failure_mode =
            RecoveryFailureMode::ContinueCompromised,
        BoundedMessageBuffer::Limits live_buffer_limits = {})
        : recovery_(recovery), limits_(limits), failure_mode_(failure_mode),
          live_buffer_(live_buffer_limits) {}

    // Authoritative live path with bounded buffering. Unlike on_message(),
    // this method owns delivery of the current message as well as recovered
    // messages, so downstream mutation follows exact sequence order.
    SequenceEvent on_live_message(
        std::string_view session, std::uint64_t sequence,
        const std::uint8_t* data, std::uint16_t length,
        const ReplayMessageHandler& delivery_handler) {
        return on_live_message(session, sequence, data, length, std::nullopt,
                               delivery_handler);
    }

    SequenceEvent on_live_message(
        std::string_view session, std::uint64_t sequence,
        const std::uint8_t* data, std::uint16_t length,
        std::optional<std::uint64_t> metadata,
        const ReplayMessageHandler& delivery_handler) {
        METHOD_TRACE("SequenceTracker::on_live_message");
        if (!bind_or_validate_session(session)) {
            return SequenceEvent::SESSION_QUARANTINED;
        }
        if (state_ == SessionSequenceState::Quarantined) {
            return SequenceEvent::SESSION_QUARANTINED;
        }
        if (state_ == SessionSequenceState::Closed) {
            return SequenceEvent::SESSION_CLOSED;
        }
        if (length != 0 && data == nullptr) {
            last_recovery_failure_ = RecoveryFailure::InvalidPayload;
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }
        if (state_ == SessionSequenceState::Recovering) {
            return buffer_live(sequence, data, length, metadata);
        }
        if (!sequence_initialized_) {
            sequence_initialized_ = true;
            expected_sequence_ = sequence;
        }
        if (sequence < expected_sequence_) {
            ++stats_.duplicates;
            return SequenceEvent::DUPLICATE;
        }
        if (sequence == expected_sequence_) {
            if (!delivery_handler ||
                !deliver_live(sequence, data, length, metadata,
                              delivery_handler)) {
                last_recovery_failure_ = RecoveryFailure::DeliveryRejected;
                state_ = SessionSequenceState::Quarantined;
                return SequenceEvent::RECOVERY_FAILED;
            }
            advance_past(sequence);
            ++stats_.in_order;
            return SequenceEvent::IN_ORDER;
        }

        record_gap(expected_sequence_, sequence - expected_sequence_);
        ++stats_.recovery_attempts;
        const bool was_compromised =
            state_ == SessionSequenceState::Compromised;
        state_ = SessionSequenceState::Recovering;
        const std::uint64_t missing = sequence - expected_sequence_;
        if (stage_and_deliver(expected_sequence_, missing, delivery_handler)) {
            ++stats_.recovered_gaps;
            stats_.recovered_messages += missing;
            expected_sequence_ = sequence;
            if (!deliver_live(sequence, data, length, metadata,
                              delivery_handler)) {
                last_recovery_failure_ = RecoveryFailure::DeliveryRejected;
                state_ = SessionSequenceState::Quarantined;
                return SequenceEvent::RECOVERY_FAILED;
            }
            advance_past(sequence);
            if (sequence != std::numeric_limits<std::uint64_t>::max()) {
                state_ = was_compromised ? SessionSequenceState::Compromised
                                         : SessionSequenceState::Active;
            }
            return SequenceEvent::GAP_RECOVERED;
        }

        ++stats_.recovery_failures;
        if (failure_mode_ == RecoveryFailureMode::ContinueCompromised) {
            state_ = SessionSequenceState::Compromised;
            if (!deliver_live(sequence, data, length, metadata,
                              delivery_handler)) {
                last_recovery_failure_ = RecoveryFailure::DeliveryRejected;
                state_ = SessionSequenceState::Quarantined;
                return SequenceEvent::RECOVERY_FAILED;
            }
            advance_past(sequence);
            return SequenceEvent::GAP_DETECTED;
        }
        if (!failure_allows_retry(last_recovery_failure_)) {
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }
        return buffer_live(sequence, data, length, metadata);
    }

    SequenceEvent retry_recovery(
        const ReplayMessageHandler& delivery_handler) {
        if (state_ != SessionSequenceState::Recovering) {
            return state_ == SessionSequenceState::Quarantined
                ? SequenceEvent::SESSION_QUARANTINED
                : SequenceEvent::RECOVERY_FAILED;
        }
        if (!delivery_handler) {
            last_recovery_failure_ = RecoveryFailure::MissingDeliveryHandler;
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }

        auto drained = drain_live_buffer(delivery_handler);
        stats_.buffered_messages_drained += drained.messages;
        if (drained.delivery_rejected) {
            last_recovery_failure_ = RecoveryFailure::DeliveryRejected;
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }
        if (drained.sequence_exhausted) {
            state_ = SessionSequenceState::Closed;
            return SequenceEvent::GAP_RECOVERED;
        }
        if (live_buffer_.size() == 0 &&
            !recover_to_control_target(delivery_handler)) {
            return state_ == SessionSequenceState::Quarantined
                ? SequenceEvent::RECOVERY_FAILED
                : SequenceEvent::RECOVERY_PENDING;
        }
        if (live_buffer_.size() == 0) {
            return finish_recovery();
        }

        const std::uint64_t first_buffered = *live_buffer_.lowest_sequence();
        if (first_buffered < expected_sequence_) {
            last_recovery_failure_ = RecoveryFailure::UnexpectedSequence;
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }
        const std::uint64_t missing = first_buffered - expected_sequence_;
        if (missing != 0) {
            last_gap_from_ = expected_sequence_;
            last_gap_count_ = missing;
            ++stats_.recovery_attempts;
            if (!stage_and_deliver(
                    expected_sequence_, missing, delivery_handler)) {
                ++stats_.recovery_failures;
                if (!failure_allows_retry(last_recovery_failure_)) {
                    state_ = SessionSequenceState::Quarantined;
                    return SequenceEvent::RECOVERY_FAILED;
                }
                return SequenceEvent::RECOVERY_PENDING;
            }
            stats_.recovered_messages += missing;
            expected_sequence_ = first_buffered;
        }
        drained = drain_live_buffer(delivery_handler);
        stats_.buffered_messages_drained += drained.messages;
        if (drained.delivery_rejected) {
            last_recovery_failure_ = RecoveryFailure::DeliveryRejected;
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }
        if (drained.sequence_exhausted) {
            state_ = SessionSequenceState::Closed;
            ++stats_.recovered_gaps;
            return SequenceEvent::GAP_RECOVERED;
        }
        if (live_buffer_.size() == 0 &&
            !recover_to_control_target(delivery_handler)) {
            return state_ == SessionSequenceState::Quarantined
                ? SequenceEvent::RECOVERY_FAILED
                : SequenceEvent::RECOVERY_PENDING;
        }
        if (live_buffer_.size() == 0) {
            return finish_recovery();
        }
        const std::uint64_t next = *live_buffer_.lowest_sequence();
        record_gap(expected_sequence_, next - expected_sequence_);
        return SequenceEvent::RECOVERY_PENDING;
    }

    SequenceEvent on_control(
        std::string_view session, std::uint64_t next_sequence,
        bool end_of_session,
        const ReplayMessageHandler& delivery_handler = {}) {
        METHOD_TRACE("SequenceTracker::on_control");
        if (!bind_or_validate_session(session)) {
            return SequenceEvent::SESSION_QUARANTINED;
        }
        if (state_ == SessionSequenceState::Quarantined) {
            return SequenceEvent::SESSION_QUARANTINED;
        }
        if (state_ == SessionSequenceState::Closed) {
            return SequenceEvent::SESSION_CLOSED;
        }
        if (!sequence_initialized_) {
            sequence_initialized_ = true;
            expected_sequence_ = next_sequence;
            ++stats_.controls_in_order;
            if (end_of_session) state_ = SessionSequenceState::Closed;
            return end_of_session ? SequenceEvent::SESSION_CLOSED
                                  : SequenceEvent::CONTROL_IN_ORDER;
        }
        if (next_sequence < expected_sequence_) {
            ++stats_.controls_stale;
            return SequenceEvent::CONTROL_STALE;
        }
        if (state_ == SessionSequenceState::Recovering) {
            std::uint64_t known_boundary = expected_sequence_;
            if (control_target_sequence_) {
                known_boundary = std::max(
                    known_boundary, *control_target_sequence_);
            }
            if (const auto buffered = live_buffer_.lowest_sequence()) {
                known_boundary = std::max(known_boundary, *buffered);
            }
            if (next_sequence > known_boundary) {
                record_gap(
                    known_boundary, next_sequence - known_boundary);
                ++stats_.control_gaps;
            }
            if (!control_target_sequence_ ||
                next_sequence > *control_target_sequence_) {
                control_target_sequence_ = next_sequence;
            }
            close_after_recovery_ = close_after_recovery_ || end_of_session;
            return SequenceEvent::RECOVERY_PENDING;
        }
        if (next_sequence == expected_sequence_) {
            ++stats_.controls_in_order;
            if (end_of_session) {
                state_ = SessionSequenceState::Closed;
                return SequenceEvent::SESSION_CLOSED;
            }
            return SequenceEvent::CONTROL_IN_ORDER;
        }

        const std::uint64_t missing = next_sequence - expected_sequence_;
        const bool was_compromised =
            state_ == SessionSequenceState::Compromised;
        record_gap(expected_sequence_, missing);
        ++stats_.control_gaps;
        ++stats_.recovery_attempts;
        state_ = SessionSequenceState::Recovering;
        control_target_sequence_ = next_sequence;
        close_after_recovery_ = end_of_session;
        if (stage_and_deliver(
                expected_sequence_, missing, delivery_handler)) {
            ++stats_.recovered_gaps;
            stats_.recovered_messages += missing;
            expected_sequence_ = next_sequence;
            control_target_sequence_.reset();
            state_ = was_compromised
                ? SessionSequenceState::Compromised
                : end_of_session ? SessionSequenceState::Closed
                                 : SessionSequenceState::Active;
            close_after_recovery_ = false;
            return SequenceEvent::GAP_RECOVERED;
        }

        ++stats_.recovery_failures;
        if (failure_mode_ == RecoveryFailureMode::ContinueCompromised) {
            expected_sequence_ = next_sequence;
            control_target_sequence_.reset();
            close_after_recovery_ = false;
            state_ = SessionSequenceState::Compromised;
            return SequenceEvent::GAP_DETECTED;
        }
        if (!failure_allows_retry(last_recovery_failure_)) {
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }
        return SequenceEvent::RECOVERY_PENDING;
    }

    // Establishes the next live position supplied by an independently
    // verified complete rebuild. This is not a received control message and
    // therefore does not alter protocol-message counters.
    [[nodiscard]] bool initialize_after_rebuild(
        std::string_view session, std::uint64_t next_sequence) noexcept {
        if (sequence_initialized_ ||
            state_ != SessionSequenceState::Uninitialized ||
            !bind_or_validate_session(session)) {
            return false;
        }
        sequence_initialized_ = true;
        expected_sequence_ = next_sequence;
        state_ = SessionSequenceState::Active;
        return true;
    }

    SequenceEvent on_message(
        std::string_view session, std::uint64_t sequence,
        const ReplayMessageHandler& replay_handler = {}) {
        METHOD_TRACE("SequenceTracker::on_message");
        if (!bind_or_validate_session(session)) {
            return SequenceEvent::SESSION_QUARANTINED;
        }
        if (state_ == SessionSequenceState::Quarantined) {
            return SequenceEvent::SESSION_QUARANTINED;
        }
        if (state_ == SessionSequenceState::Closed) {
            return SequenceEvent::SESSION_CLOSED;
        }

        if (!sequence_initialized_) {
            sequence_initialized_ = true;
            expected_sequence_ = sequence;
        }
        if (sequence < expected_sequence_) {
            ++stats_.duplicates;
            return SequenceEvent::DUPLICATE;
        }
        if (sequence == expected_sequence_) {
            advance_past(sequence);
            ++stats_.in_order;
            return SequenceEvent::IN_ORDER;
        }

        const std::uint64_t missing = sequence - expected_sequence_;
        last_gap_from_ = expected_sequence_;
        last_gap_count_ = missing;
        ++stats_.gaps;
        if (stats_.messages_lost <=
            std::numeric_limits<std::uint64_t>::max() - missing) {
            stats_.messages_lost += missing;
        } else {
            stats_.messages_lost = std::numeric_limits<std::uint64_t>::max();
        }
        ++stats_.recovery_attempts;

        const bool was_compromised =
            state_ == SessionSequenceState::Compromised;
        state_ = SessionSequenceState::Recovering;
        if (stage_and_deliver(expected_sequence_, missing, replay_handler)) {
            ++stats_.recovered_gaps;
            stats_.recovered_messages += missing;
            advance_past(sequence);
            if (sequence != std::numeric_limits<std::uint64_t>::max()) {
                state_ = was_compromised ? SessionSequenceState::Compromised
                                         : SessionSequenceState::Active;
            }
            return SequenceEvent::GAP_RECOVERED;
        }

        ++stats_.recovery_failures;
        if (failure_mode_ == RecoveryFailureMode::Quarantine) {
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::RECOVERY_FAILED;
        }
        state_ = SessionSequenceState::Compromised;
        advance_past(sequence);
        return SequenceEvent::GAP_DETECTED;
    }

    void quarantine() noexcept {
        if (state_ != SessionSequenceState::Closed) {
            state_ = SessionSequenceState::Quarantined;
        }
    }

    void close() noexcept { state_ = SessionSequenceState::Closed; }

    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::uint64_t expected_sequence() const noexcept {
        return expected_sequence_;
    }
    [[nodiscard]] bool sequence_initialized() const noexcept {
        return sequence_initialized_;
    }
    [[nodiscard]] std::string_view session() const noexcept { return session_; }
    [[nodiscard]] SessionSequenceState state() const noexcept { return state_; }
    [[nodiscard]] RecoveryFailure last_recovery_failure() const noexcept {
        return last_recovery_failure_;
    }
    [[nodiscard]] std::uint64_t last_gap_from() const noexcept {
        return last_gap_from_;
    }
    [[nodiscard]] std::uint64_t last_gap_count() const noexcept {
        return last_gap_count_;
    }
    [[nodiscard]] std::size_t buffered_message_count() const noexcept {
        return live_buffer_.size();
    }
    [[nodiscard]] std::size_t buffered_byte_count() const noexcept {
        return live_buffer_.bytes();
    }
    // Set only while on_live_message() owns delivery of one live message,
    // whether immediate or buffered. Replayed gap messages have no live
    // capture metadata here.
    [[nodiscard]] std::optional<std::uint64_t>
    current_delivery_metadata() const noexcept {
        return current_delivery_metadata_;
    }

private:
    struct StagedMessage final {
        std::uint64_t sequence = 0;
        std::size_t offset = 0;
        std::uint16_t length = 0;
    };

    bool bind_or_validate_session(std::string_view session) {
        if (session.empty() || session.size() > 10) {
            state_ = SessionSequenceState::Quarantined;
            return false;
        }
        if (state_ == SessionSequenceState::Uninitialized) {
            session_.assign(session);
            state_ = SessionSequenceState::Active;
            return true;
        }
        if (session_ != session) {
            state_ = SessionSequenceState::Quarantined;
            return false;
        }
        return true;
    }

    void record_gap(std::uint64_t first, std::uint64_t count) noexcept {
        last_gap_from_ = first;
        last_gap_count_ = count;
        ++stats_.gaps;
        if (stats_.messages_lost <=
            std::numeric_limits<std::uint64_t>::max() - count) {
            stats_.messages_lost += count;
        } else {
            stats_.messages_lost = std::numeric_limits<std::uint64_t>::max();
        }
    }

    [[nodiscard]] static bool failure_allows_retry(
        RecoveryFailure failure) noexcept {
        return failure == RecoveryFailure::ProviderFailure ||
               failure == RecoveryFailure::IncompleteRange ||
               failure == RecoveryFailure::UnexpectedSequence;
    }

    SequenceEvent buffer_live(std::uint64_t sequence,
                              const std::uint8_t* data,
                              std::uint16_t length,
                              std::optional<std::uint64_t> metadata) noexcept {
        if (sequence < expected_sequence_) {
            ++stats_.duplicates;
            return SequenceEvent::DUPLICATE;
        }
        const auto result = live_buffer_.insert(
            sequence, data, length, metadata);
        switch (result) {
        case BoundedMessageBuffer::InsertResult::Inserted:
            ++stats_.live_messages_buffered;
            stats_.live_bytes_buffered += length;
            return SequenceEvent::RECOVERY_PENDING;
        case BoundedMessageBuffer::InsertResult::Duplicate:
            ++stats_.duplicates;
            ++stats_.buffered_duplicates;
            return SequenceEvent::DUPLICATE;
        case BoundedMessageBuffer::InsertResult::ConflictingDuplicate:
            last_recovery_failure_ =
                RecoveryFailure::ConflictingBufferedMessage;
            break;
        case BoundedMessageBuffer::InsertResult::MessageCapacityExceeded:
            last_recovery_failure_ = RecoveryFailure::MessageCapacityExceeded;
            ++stats_.buffer_capacity_failures;
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::BUFFER_CAPACITY_EXHAUSTED;
        case BoundedMessageBuffer::InsertResult::ByteCapacityExceeded:
            last_recovery_failure_ = RecoveryFailure::ByteCapacityExceeded;
            ++stats_.buffer_capacity_failures;
            state_ = SessionSequenceState::Quarantined;
            return SequenceEvent::BUFFER_CAPACITY_EXHAUSTED;
        case BoundedMessageBuffer::InsertResult::InvalidPayload:
            last_recovery_failure_ = RecoveryFailure::InvalidPayload;
            break;
        }
        state_ = SessionSequenceState::Quarantined;
        return SequenceEvent::RECOVERY_FAILED;
    }

    BoundedMessageBuffer::DrainResult drain_live_buffer(
        const ReplayMessageHandler& delivery_handler) {
        return live_buffer_.drain_contiguous(
            expected_sequence_,
            [&](std::uint64_t sequence, const std::uint8_t* data,
                std::uint16_t length,
                std::optional<std::uint64_t> metadata) {
                return deliver_live(sequence, data, length, metadata,
                                    delivery_handler);
            });
    }

    bool recover_to_control_target(
        const ReplayMessageHandler& delivery_handler) {
        if (!control_target_sequence_ ||
            expected_sequence_ >= *control_target_sequence_) {
            return true;
        }
        const std::uint64_t missing =
            *control_target_sequence_ - expected_sequence_;
        last_gap_from_ = expected_sequence_;
        last_gap_count_ = missing;
        ++stats_.recovery_attempts;
        if (!stage_and_deliver(
                expected_sequence_, missing, delivery_handler)) {
            ++stats_.recovery_failures;
            if (!failure_allows_retry(last_recovery_failure_)) {
                state_ = SessionSequenceState::Quarantined;
            }
            return false;
        }
        stats_.recovered_messages += missing;
        expected_sequence_ = *control_target_sequence_;
        return true;
    }

    SequenceEvent finish_recovery() noexcept {
        control_target_sequence_.reset();
        ++stats_.recovered_gaps;
        state_ = close_after_recovery_ ? SessionSequenceState::Closed
                                       : SessionSequenceState::Active;
        close_after_recovery_ = false;
        return SequenceEvent::GAP_RECOVERED;
    }

    bool deliver_live(std::uint64_t sequence, const std::uint8_t* data,
                      std::uint16_t length,
                      std::optional<std::uint64_t> metadata,
                      const ReplayMessageHandler& delivery_handler) {
        current_delivery_metadata_ = metadata;
        try {
            const bool accepted = delivery_handler(sequence, data, length);
            current_delivery_metadata_.reset();
            return accepted;
        } catch (...) {
            current_delivery_metadata_.reset();
            throw;
        }
    }

    void advance_past(std::uint64_t sequence) noexcept {
        if (sequence == std::numeric_limits<std::uint64_t>::max()) {
            expected_sequence_ = sequence;
            state_ = SessionSequenceState::Closed;
        } else {
            expected_sequence_ = sequence + 1;
        }
    }

    bool stage_and_deliver(std::uint64_t first, std::uint64_t count,
                           const ReplayMessageHandler& replay_handler) {
        last_recovery_failure_ = RecoveryFailure::None;
        if (count > limits_.max_messages ||
            count > static_cast<std::uint64_t>(
                        std::numeric_limits<std::size_t>::max())) {
            last_recovery_failure_ = RecoveryFailure::MessageCapacityExceeded;
            return false;
        }

        std::vector<StagedMessage> messages;
        std::vector<std::uint8_t> bytes;
        bool valid = true;
        try {
            messages.reserve(static_cast<std::size_t>(count));
            const std::size_t estimated =
                count > limits_.max_bytes / 64u
                    ? limits_.max_bytes
                    : static_cast<std::size_t>(count) * 64u;
            bytes.reserve(estimated);
            const ReplayMessageHandler stage =
                [&](std::uint64_t sequence, const std::uint8_t* data,
                    std::uint16_t length) -> bool {
                    if (!valid) return false;
                    if (messages.size() >= static_cast<std::size_t>(count)) {
                        last_recovery_failure_ =
                            RecoveryFailure::MessageCapacityExceeded;
                        valid = false;
                        return false;
                    }
                    const std::uint64_t expected =
                        first + static_cast<std::uint64_t>(messages.size());
                    if (sequence != expected) {
                        last_recovery_failure_ =
                            RecoveryFailure::UnexpectedSequence;
                        valid = false;
                        return false;
                    }
                    if (length != 0 && data == nullptr) {
                        last_recovery_failure_ = RecoveryFailure::InvalidPayload;
                        valid = false;
                        return false;
                    }
                    if (static_cast<std::size_t>(length) >
                        limits_.max_bytes - bytes.size()) {
                        last_recovery_failure_ =
                            RecoveryFailure::ByteCapacityExceeded;
                        valid = false;
                        return false;
                    }
                    const std::size_t offset = bytes.size();
                    if (length != 0) bytes.insert(bytes.end(), data, data + length);
                    messages.push_back({sequence, offset, length});
                    return true;
                };

            const bool provider_ok = recovery_.request_replay(
                session_, first, count, stage);
            if (!provider_ok) {
                if (last_recovery_failure_ == RecoveryFailure::None) {
                    last_recovery_failure_ = RecoveryFailure::ProviderFailure;
                }
                return false;
            }
            if (!valid) return false;
            if (messages.size() != static_cast<std::size_t>(count)) {
                last_recovery_failure_ = RecoveryFailure::IncompleteRange;
                return false;
            }
            if (!replay_handler) {
                last_recovery_failure_ =
                    RecoveryFailure::MissingDeliveryHandler;
                return false;
            }
            for (const auto& message : messages) {
                const std::uint8_t* data = message.length == 0
                    ? nullptr : bytes.data() + message.offset;
                if (!replay_handler(message.sequence, data, message.length)) {
                    last_recovery_failure_ = RecoveryFailure::DeliveryRejected;
                    return false;
                }
            }
        } catch (...) {
            last_recovery_failure_ = RecoveryFailure::DeliveryException;
            return false;
        }
        const auto recovered_bytes = static_cast<std::uint64_t>(bytes.size());
        if (stats_.recovered_bytes <=
            std::numeric_limits<std::uint64_t>::max() - recovered_bytes) {
            stats_.recovered_bytes += recovered_bytes;
        } else {
            stats_.recovered_bytes = std::numeric_limits<std::uint64_t>::max();
        }
        return true;
    }

    IGapRecoveryClient& recovery_;
    RecoveryLimits limits_;
    RecoveryFailureMode failure_mode_;
    BoundedMessageBuffer live_buffer_;
    std::string session_;
    std::uint64_t expected_sequence_ = 0;
    std::uint64_t last_gap_from_ = 0;
    std::uint64_t last_gap_count_ = 0;
    bool sequence_initialized_ = false;
    SessionSequenceState state_ = SessionSequenceState::Uninitialized;
    RecoveryFailure last_recovery_failure_ = RecoveryFailure::None;
    std::optional<std::uint64_t> current_delivery_metadata_;
    std::optional<std::uint64_t> control_target_sequence_;
    bool close_after_recovery_ = false;
    Stats stats_{};
};

class MultiSessionSequenceTracker final {
public:
    explicit MultiSessionSequenceTracker(
        IGapRecoveryClient& recovery, std::size_t max_sessions = 8,
        RecoveryLimits limits = {},
        RecoveryFailureMode failure_mode =
            RecoveryFailureMode::ContinueCompromised,
        BoundedMessageBuffer::Limits live_buffer_limits = {})
        : recovery_(recovery), max_sessions_(max_sessions), limits_(limits),
          failure_mode_(failure_mode), live_buffer_limits_(live_buffer_limits) {
        trackers_.reserve(max_sessions_);
    }

    SequenceEvent on_message(
        std::string_view session, std::uint64_t sequence,
        const ReplayMessageHandler& replay_handler = {}) {
        if (auto* tracker = find(session)) {
            return tracker->on_message(session, sequence, replay_handler);
        }
        if (trackers_.size() >= max_sessions_) {
            ++session_capacity_exhaustions_;
            return SequenceEvent::SESSION_CAPACITY_EXHAUSTED;
        }
        trackers_.emplace_back(
            std::string(session),
            SequenceTracker(
                recovery_, limits_, failure_mode_, live_buffer_limits_));
        return trackers_.back().second.on_message(
            session, sequence, replay_handler);
    }

    SequenceEvent on_live_message(
        std::string_view session, std::uint64_t sequence,
        const std::uint8_t* data, std::uint16_t length,
        const ReplayMessageHandler& delivery_handler) {
        return on_live_message(session, sequence, data, length, std::nullopt,
                               delivery_handler);
    }

    SequenceEvent on_live_message(
        std::string_view session, std::uint64_t sequence,
        const std::uint8_t* data, std::uint16_t length,
        std::optional<std::uint64_t> metadata,
        const ReplayMessageHandler& delivery_handler) {
        if (auto* tracker = find(session)) {
            return tracker->on_live_message(
                session, sequence, data, length, metadata, delivery_handler);
        }
        if (trackers_.size() >= max_sessions_) {
            ++session_capacity_exhaustions_;
            return SequenceEvent::SESSION_CAPACITY_EXHAUSTED;
        }
        trackers_.emplace_back(
            std::string(session),
            SequenceTracker(
                recovery_, limits_, failure_mode_, live_buffer_limits_));
        return trackers_.back().second.on_live_message(
            session, sequence, data, length, metadata, delivery_handler);
    }

    SequenceEvent on_control(
        std::string_view session, std::uint64_t next_sequence,
        bool end_of_session,
        const ReplayMessageHandler& delivery_handler = {}) {
        if (auto* tracker = find(session)) {
            return tracker->on_control(
                session, next_sequence, end_of_session, delivery_handler);
        }
        if (trackers_.size() >= max_sessions_) {
            ++session_capacity_exhaustions_;
            return SequenceEvent::SESSION_CAPACITY_EXHAUSTED;
        }
        trackers_.emplace_back(
            std::string(session),
            SequenceTracker(
                recovery_, limits_, failure_mode_, live_buffer_limits_));
        return trackers_.back().second.on_control(
            session, next_sequence, end_of_session, delivery_handler);
    }

    SequenceEvent retry_recovery(
        std::string_view session,
        const ReplayMessageHandler& delivery_handler) {
        auto* tracker = find(session);
        return tracker == nullptr
            ? SequenceEvent::RECOVERY_FAILED
            : tracker->retry_recovery(delivery_handler);
    }

    [[nodiscard]] SequenceTracker* find(std::string_view session) noexcept {
        for (auto& entry : trackers_) {
            if (entry.first == session) return &entry.second;
        }
        return nullptr;
    }

    [[nodiscard]] const SequenceTracker* find(
        std::string_view session) const noexcept {
        for (const auto& entry : trackers_) {
            if (entry.first == session) return &entry.second;
        }
        return nullptr;
    }

    [[nodiscard]] SequenceTracker::Stats aggregate_stats() const noexcept {
        SequenceTracker::Stats total = retired_stats_;
        for (const auto& entry : trackers_) {
            add_stats(total, entry.second.stats());
        }
        return total;
    }

    // Replaces all active sequence spaces after a complete channel rebuild.
    // Candidate construction happens first, so allocation failure preserves the
    // current trackers and their operational state.
    [[nodiscard]] bool reset_after_rebuild(
        std::string_view session, std::uint64_t next_sequence) noexcept {
        if (session.empty() || session.size() > 10 || max_sessions_ == 0) {
            return false;
        }
        try {
            std::vector<std::pair<std::string, SequenceTracker>> replacement;
            replacement.reserve(max_sessions_);
            replacement.emplace_back(
                std::string(session),
                SequenceTracker(
                    recovery_, limits_, failure_mode_, live_buffer_limits_));
            if (!replacement.back().second.initialize_after_rebuild(
                    session, next_sequence)) {
                return false;
            }
            retired_stats_ = aggregate_stats();
            retired_session_count_ += trackers_.size();
            trackers_.swap(replacement);
            return true;
        } catch (...) {
            return false;
        }
    }

    [[nodiscard]] std::size_t session_count() const noexcept {
        return trackers_.size();
    }
    [[nodiscard]] std::uint64_t sessions_observed() const noexcept {
        return retired_session_count_ + trackers_.size();
    }
    bool close_session(std::string_view session) noexcept {
        auto* tracker = find(session);
        if (tracker == nullptr) return false;
        tracker->close();
        return true;
    }
    [[nodiscard]] std::uint64_t session_capacity_exhaustions() const noexcept {
        return session_capacity_exhaustions_;
    }
    [[nodiscard]] bool all_sessions_authoritative() const noexcept {
        for (const auto& entry : trackers_) {
            const auto state = entry.second.state();
            if (state != SessionSequenceState::Active &&
                state != SessionSequenceState::Closed) {
                return false;
            }
        }
        return true;
    }

private:
    static void add_stats(SequenceTracker::Stats& total,
                          const SequenceTracker::Stats& stats) noexcept {
        total.gaps += stats.gaps;
        total.messages_lost += stats.messages_lost;
        total.duplicates += stats.duplicates;
        total.in_order += stats.in_order;
        total.recovery_attempts += stats.recovery_attempts;
        total.recovery_failures += stats.recovery_failures;
        total.recovered_gaps += stats.recovered_gaps;
        total.recovered_messages += stats.recovered_messages;
        total.recovered_bytes += stats.recovered_bytes;
        total.live_messages_buffered += stats.live_messages_buffered;
        total.live_bytes_buffered += stats.live_bytes_buffered;
        total.buffered_duplicates += stats.buffered_duplicates;
        total.buffered_messages_drained += stats.buffered_messages_drained;
        total.buffer_capacity_failures += stats.buffer_capacity_failures;
        total.controls_in_order += stats.controls_in_order;
        total.controls_stale += stats.controls_stale;
        total.control_gaps += stats.control_gaps;
    }

    IGapRecoveryClient& recovery_;
    std::size_t max_sessions_;
    RecoveryLimits limits_;
    RecoveryFailureMode failure_mode_;
    BoundedMessageBuffer::Limits live_buffer_limits_;
    std::vector<std::pair<std::string, SequenceTracker>> trackers_;
    SequenceTracker::Stats retired_stats_{};
    std::uint64_t retired_session_count_ = 0;
    std::uint64_t session_capacity_exhaustions_ = 0;
};

}  // namespace net

#endif
