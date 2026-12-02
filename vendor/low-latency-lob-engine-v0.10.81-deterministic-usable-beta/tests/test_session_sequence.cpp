#include <cassert>
#include <cstdint>
#include <string_view>
#include <vector>

#include "net/SequenceTracker.h"

namespace {

struct Recovery final : net::IGapRecoveryClient {
    enum class Behavior {
        Complete,
        Incomplete,
        OutOfOrder,
        Oversized,
        FailAfterPartial,
        FailImmediately,
    };

    Behavior behavior = Behavior::Complete;
    std::uint64_t calls = 0;
    std::uint64_t requested_from = 0;
    std::uint64_t requested_count = 0;
    bool delivery_observed_during_request = false;
    const std::vector<std::uint64_t>* delivered = nullptr;

    bool request_replay(std::string_view, std::uint64_t from,
                        std::uint64_t count,
                        const net::ReplayMessageHandler& handler) override {
        ++calls;
        requested_from = from;
        requested_count = count;
        const auto emit = [&](std::uint64_t sequence, std::uint16_t length) {
            std::vector<std::uint8_t> payload(length, 0x5a);
            handler(sequence, payload.data(), length);
            delivery_observed_during_request =
                delivery_observed_during_request ||
                (delivered != nullptr && !delivered->empty());
        };

        switch (behavior) {
        case Behavior::Complete:
            for (std::uint64_t index = 0; index < count; ++index) {
                emit(from + index, 1);
            }
            return true;
        case Behavior::Incomplete:
            if (count != 0) emit(from, 1);
            return true;
        case Behavior::OutOfOrder:
            if (count != 0) emit(from + 1, 1);
            return true;
        case Behavior::Oversized:
            emit(from, 5);
            return true;
        case Behavior::FailAfterPartial:
            if (count != 0) emit(from, 1);
            return false;
        case Behavior::FailImmediately:
            return false;
        }
        return false;
    }
};

void test_complete_range_is_staged_before_delivery() {
    Recovery recovery;
    std::vector<std::uint64_t> delivered;
    recovery.delivered = &delivered;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine);
    const net::ReplayMessageHandler handler =
        [&](std::uint64_t sequence, const std::uint8_t* data,
            std::uint16_t length) {
            assert(data != nullptr && length == 1 && data[0] == 0x5a);
            delivered.push_back(sequence);
            return true;
        };

    assert(tracker.on_message("SESSION001", 10, handler) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_message("SESSION001", 13, handler) ==
           net::SequenceEvent::GAP_RECOVERED);
    assert(!recovery.delivery_observed_during_request);
    assert((delivered == std::vector<std::uint64_t>{11, 12}));
    assert(recovery.requested_from == 11 && recovery.requested_count == 2);
    assert(tracker.expected_sequence() == 14);
    assert(tracker.state() == net::SessionSequenceState::Active);
    assert(tracker.last_recovery_failure() == net::RecoveryFailure::None);
    const auto& stats = tracker.stats();
    assert(stats.gaps == 1 && stats.recovery_attempts == 1);
    assert(stats.recovered_gaps == 1 && stats.recovered_messages == 2);
    assert(stats.recovered_bytes == 2 && stats.recovery_failures == 0);
}

void test_incomplete_and_out_of_order_ranges_never_deliver() {
    for (const auto behavior : {Recovery::Behavior::Incomplete,
                                Recovery::Behavior::OutOfOrder}) {
        Recovery recovery;
        recovery.behavior = behavior;
        std::vector<std::uint64_t> delivered;
        net::SequenceTracker tracker(
            recovery, {}, net::RecoveryFailureMode::Quarantine);
        assert(tracker.on_message("SESSION001", 20) ==
               net::SequenceEvent::IN_ORDER);
        assert(tracker.on_message(
                   "SESSION001", 23,
                   [&](std::uint64_t sequence, const std::uint8_t*,
                       std::uint16_t) {
                       delivered.push_back(sequence);
                       return true;
                   }) ==
               net::SequenceEvent::RECOVERY_FAILED);
        assert(delivered.empty());
        assert(tracker.expected_sequence() == 21);
        assert(tracker.state() == net::SessionSequenceState::Quarantined);
        assert(tracker.stats().recovery_failures == 1);
        const auto expected_failure = behavior == Recovery::Behavior::Incomplete
            ? net::RecoveryFailure::IncompleteRange
            : net::RecoveryFailure::UnexpectedSequence;
        assert(tracker.last_recovery_failure() == expected_failure);
        assert(tracker.on_message("SESSION001", 21) ==
               net::SequenceEvent::SESSION_QUARANTINED);
    }
}

void test_recovery_limits_are_enforced_before_partial_delivery() {
    Recovery oversized;
    oversized.behavior = Recovery::Behavior::Oversized;
    net::SequenceTracker byte_limited(
        oversized, net::RecoveryLimits{4, 4},
        net::RecoveryFailureMode::Quarantine);
    assert(byte_limited.on_message("SESSION001", 1) ==
           net::SequenceEvent::IN_ORDER);
    assert(byte_limited.on_message(
               "SESSION001", 3,
               [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
                   return true;
               }) ==
           net::SequenceEvent::RECOVERY_FAILED);
    assert(byte_limited.last_recovery_failure() ==
           net::RecoveryFailure::ByteCapacityExceeded);

    Recovery unused;
    net::SequenceTracker message_limited(
        unused, net::RecoveryLimits{1, 64},
        net::RecoveryFailureMode::Quarantine);
    assert(message_limited.on_message("SESSION002", 1) ==
           net::SequenceEvent::IN_ORDER);
    assert(message_limited.on_message(
               "SESSION002", 4,
               [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
                   return true;
               }) ==
           net::SequenceEvent::RECOVERY_FAILED);
    assert(unused.calls == 0);
    assert(message_limited.last_recovery_failure() ==
           net::RecoveryFailure::MessageCapacityExceeded);
}

void test_best_effort_state_is_sticky() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailAfterPartial;
    std::vector<std::uint64_t> delivered;
    net::SequenceTracker tracker(recovery);
    assert(tracker.on_message("SESSION001", 100) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_message(
               "SESSION001", 102,
               [&](std::uint64_t sequence, const std::uint8_t*,
                   std::uint16_t) {
                   delivered.push_back(sequence);
                   return true;
               }) ==
           net::SequenceEvent::GAP_DETECTED);
    assert(delivered.empty());
    assert(tracker.state() == net::SessionSequenceState::Compromised);
    assert(tracker.expected_sequence() == 103);
    assert(tracker.last_recovery_failure() ==
           net::RecoveryFailure::ProviderFailure);
    assert(tracker.on_message("SESSION001", 103) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.state() == net::SessionSequenceState::Compromised);
}

void test_downstream_rejection_cannot_complete_recovery() {
    Recovery recovery;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine);
    assert(tracker.on_message("SESSION001", 10) ==
           net::SequenceEvent::IN_ORDER);
    std::uint64_t deliveries = 0;
    assert(tracker.on_message(
               "SESSION001", 13,
               [&](std::uint64_t, const std::uint8_t*, std::uint16_t) {
                   ++deliveries;
                   return false;
               }) == net::SequenceEvent::RECOVERY_FAILED);
    assert(deliveries == 1);
    assert(tracker.last_recovery_failure() ==
           net::RecoveryFailure::DeliveryRejected);
    assert(tracker.state() == net::SessionSequenceState::Quarantined);
    assert(tracker.stats().recovered_gaps == 0);
}

void test_session_identity_capacity_and_isolation() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailImmediately;
    net::MultiSessionSequenceTracker tracker(
        recovery, 2, {}, net::RecoveryFailureMode::Quarantine);
    assert(tracker.on_message("SESSION001", 10) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_message("SESSION002", 50) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_message(
               "SESSION001", 12,
               [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
                   return true;
               }) ==
           net::SequenceEvent::RECOVERY_FAILED);
    assert(tracker.on_message("SESSION002", 51) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.find("SESSION001")->state() ==
           net::SessionSequenceState::Quarantined);
    assert(tracker.find("SESSION002")->state() ==
           net::SessionSequenceState::Active);
    assert(tracker.on_message("SESSION003", 1) ==
           net::SequenceEvent::SESSION_CAPACITY_EXHAUSTED);
    assert(tracker.session_count() == 2);
    assert(tracker.session_capacity_exhaustions() == 1);
}

void test_complete_rebuild_replaces_sequences_without_resetting_history() {
    Recovery recovery;
    net::MultiSessionSequenceTracker tracker(recovery, 2);
    assert(tracker.on_message("SESSION001", 10) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_message("SESSION001", 11) ==
           net::SequenceEvent::IN_ORDER);
    assert(!tracker.reset_after_rebuild("", 50));
    assert(tracker.find("SESSION001") != nullptr);

    assert(tracker.reset_after_rebuild("SESSION002", 50));
    assert(tracker.find("SESSION001") == nullptr);
    const auto* replacement = tracker.find("SESSION002");
    assert(replacement != nullptr);
    assert(replacement->state() == net::SessionSequenceState::Active);
    assert(replacement->expected_sequence() == 50);
    assert(tracker.session_count() == 1);
    assert(tracker.sessions_observed() == 2);
    assert(tracker.aggregate_stats().in_order == 2);
    assert(tracker.aggregate_stats().controls_in_order == 0);

    assert(tracker.on_message("SESSION002", 50) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.aggregate_stats().in_order == 3);
}

void test_identity_mismatch_and_close_are_terminal() {
    Recovery recovery;
    net::SequenceTracker mismatch(recovery);
    assert(mismatch.on_message("SESSION001", 1) ==
           net::SequenceEvent::IN_ORDER);
    assert(mismatch.on_message("SESSION002", 2) ==
           net::SequenceEvent::SESSION_QUARANTINED);
    assert(mismatch.state() == net::SessionSequenceState::Quarantined);

    net::SequenceTracker closed(recovery);
    assert(closed.on_message("SESSION001", 1) ==
           net::SequenceEvent::IN_ORDER);
    closed.close();
    assert(closed.on_message("SESSION001", 2) ==
           net::SequenceEvent::SESSION_CLOSED);
}

void test_live_messages_buffer_until_controlled_retry() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine, {4, 16});
    std::vector<std::uint64_t> delivered;
    const net::ReplayMessageHandler handler =
        [&](std::uint64_t sequence, const std::uint8_t*, std::uint16_t) {
            delivered.push_back(sequence);
            return true;
        };
    const std::uint8_t payload = 1;
    assert(tracker.on_live_message(
               "SESSION001", 10, &payload, 1, handler) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_live_message(
               "SESSION001", 13, &payload, 1, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(tracker.on_live_message(
               "SESSION001", 14, &payload, 1, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(tracker.on_live_message(
               "SESSION001", 12, &payload, 1, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert((delivered == std::vector<std::uint64_t>{10}));
    assert(tracker.state() == net::SessionSequenceState::Recovering);
    assert(tracker.expected_sequence() == 11);
    assert(tracker.buffered_message_count() == 3);

    recovery.behavior = Recovery::Behavior::Complete;
    assert(tracker.retry_recovery(handler) ==
           net::SequenceEvent::GAP_RECOVERED);
    assert((delivered ==
            std::vector<std::uint64_t>{10, 11, 12, 13, 14}));
    assert(tracker.state() == net::SessionSequenceState::Active);
    assert(tracker.expected_sequence() == 15);
    assert(tracker.buffered_message_count() == 0);
    assert(tracker.stats().live_messages_buffered == 3);
    assert(tracker.stats().buffered_messages_drained == 3);
}

void test_late_live_message_can_close_gap_without_second_provider_call() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine, {3, 8});
    std::vector<std::uint64_t> delivered;
    const net::ReplayMessageHandler handler =
        [&](std::uint64_t sequence, const std::uint8_t*, std::uint16_t) {
            delivered.push_back(sequence);
            return true;
        };
    const std::uint8_t payload = 2;
    assert(tracker.on_live_message(
               "SESSION001", 1, &payload, 1, handler) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_live_message(
               "SESSION001", 3, &payload, 1, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(tracker.on_live_message(
               "SESSION001", 2, &payload, 1, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(recovery.calls == 1);
    assert(tracker.retry_recovery(handler) ==
           net::SequenceEvent::GAP_RECOVERED);
    assert(recovery.calls == 1);
    assert((delivered == std::vector<std::uint64_t>{1, 2, 3}));
}

void test_live_buffer_saturation_and_conflict_quarantine() {
    const std::uint8_t first = 1;
    const std::uint8_t second = 2;

    Recovery capacity_recovery;
    capacity_recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker capacity(
        capacity_recovery, {}, net::RecoveryFailureMode::Quarantine, {1, 1});
    const net::ReplayMessageHandler accept =
        [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            return true;
        };
    assert(capacity.on_live_message(
               "SESSION001", 1, &first, 1, accept) ==
           net::SequenceEvent::IN_ORDER);
    assert(capacity.on_live_message(
               "SESSION001", 3, &first, 1, accept) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(capacity.on_live_message(
               "SESSION001", 4, &first, 1, accept) ==
           net::SequenceEvent::BUFFER_CAPACITY_EXHAUSTED);
    assert(capacity.state() == net::SessionSequenceState::Quarantined);
    assert(capacity.stats().buffer_capacity_failures == 1);

    Recovery conflict_recovery;
    conflict_recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker conflict(
        conflict_recovery, {}, net::RecoveryFailureMode::Quarantine, {2, 4});
    assert(conflict.on_live_message(
               "SESSION002", 1, &first, 1, accept) ==
           net::SequenceEvent::IN_ORDER);
    assert(conflict.on_live_message(
               "SESSION002", 3, &first, 1, accept) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(conflict.on_live_message(
               "SESSION002", 3, &second, 1, accept) ==
           net::SequenceEvent::RECOVERY_FAILED);
    assert(conflict.last_recovery_failure() ==
           net::RecoveryFailure::ConflictingBufferedMessage);
    assert(conflict.state() == net::SessionSequenceState::Quarantined);
}

void test_retry_delivery_rejection_is_terminal() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine, {2, 4});
    const std::uint8_t payload = 1;
    const net::ReplayMessageHandler accept =
        [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            return true;
        };
    assert(tracker.on_live_message(
               "SESSION001", 1, &payload, 1, accept) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_live_message(
               "SESSION001", 3, &payload, 1, accept) ==
           net::SequenceEvent::RECOVERY_PENDING);
    recovery.behavior = Recovery::Behavior::Complete;
    assert(tracker.retry_recovery(
               [](std::uint64_t, const std::uint8_t*, std::uint16_t) {
                   return false;
               }) == net::SequenceEvent::RECOVERY_FAILED);
    assert(tracker.last_recovery_failure() ==
           net::RecoveryFailure::DeliveryRejected);
    assert(tracker.state() == net::SessionSequenceState::Quarantined);
}

void test_buffered_metadata_is_visible_only_during_live_drain() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine, {3, 8});
    const std::uint8_t payload = 1;
    std::vector<std::optional<std::uint64_t>> immediate;
    const net::ReplayMessageHandler accept =
        [&](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            immediate.push_back(tracker.current_delivery_metadata());
            return true;
        };
    assert(tracker.on_live_message(
               "SESSION001", 10, &payload, 1, 1000, accept) ==
           net::SequenceEvent::IN_ORDER);
    assert(immediate ==
           std::vector<std::optional<std::uint64_t>>{{1000}});
    assert(tracker.on_live_message(
               "SESSION001", 12, &payload, 1, 1200, accept) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(!tracker.current_delivery_metadata().has_value());

    recovery.behavior = Recovery::Behavior::Complete;
    std::vector<std::optional<std::uint64_t>> observed;
    const net::ReplayMessageHandler inspect =
        [&](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            observed.push_back(tracker.current_delivery_metadata());
            return true;
        };
    assert(tracker.retry_recovery(inspect) ==
           net::SequenceEvent::GAP_RECOVERED);
    assert(observed.size() == 2);
    assert(!observed[0].has_value());
    assert(observed[1] == std::optional<std::uint64_t>{1200});
    assert(!tracker.current_delivery_metadata().has_value());

    Recovery immediate_recovery;
    immediate_recovery.behavior = Recovery::Behavior::Complete;
    net::SequenceTracker immediate_tracker(
        immediate_recovery, {}, net::RecoveryFailureMode::Quarantine,
        {2, 4});
    std::vector<std::optional<std::uint64_t>> synchronous;
    const net::ReplayMessageHandler inspect_synchronous =
        [&](std::uint64_t, const std::uint8_t*, std::uint16_t) {
            synchronous.push_back(
                immediate_tracker.current_delivery_metadata());
            return true;
        };
    assert(immediate_tracker.on_live_message(
               "SESSION002", 20, &payload, 1, 2000,
               inspect_synchronous) == net::SequenceEvent::IN_ORDER);
    synchronous.clear();
    assert(immediate_tracker.on_live_message(
               "SESSION002", 22, &payload, 1, 2200,
               inspect_synchronous) == net::SequenceEvent::GAP_RECOVERED);
    assert(synchronous.size() == 2);
    assert(!synchronous[0].has_value());
    assert(synchronous[1] == std::optional<std::uint64_t>{2200});
}

void test_control_sequence_contract_and_deferred_close() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine, {2, 8});
    std::vector<std::uint64_t> delivered;
    const net::ReplayMessageHandler handler =
        [&](std::uint64_t sequence, const std::uint8_t*, std::uint16_t) {
            delivered.push_back(sequence);
            return true;
        };
    const std::uint8_t payload = 1;

    assert(tracker.on_control("SESSION001", 10, false, handler) ==
           net::SequenceEvent::CONTROL_IN_ORDER);
    assert(tracker.expected_sequence() == 10);
    assert(tracker.on_live_message(
               "SESSION001", 10, &payload, 1, handler) ==
           net::SequenceEvent::IN_ORDER);
    assert(tracker.on_control("SESSION001", 11, false, handler) ==
           net::SequenceEvent::CONTROL_IN_ORDER);
    assert(tracker.on_control("SESSION001", 10, false, handler) ==
           net::SequenceEvent::CONTROL_STALE);

    assert(tracker.on_control("SESSION001", 13, true, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(tracker.state() == net::SessionSequenceState::Recovering);
    assert(tracker.expected_sequence() == 11);
    assert(recovery.requested_from == 11 && recovery.requested_count == 2);
    assert(tracker.on_control("SESSION001", 13, true, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(recovery.calls == 1);
    assert(tracker.on_control("SESSION001", 14, true, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);

    recovery.behavior = Recovery::Behavior::Complete;
    assert(tracker.retry_recovery(handler) ==
           net::SequenceEvent::GAP_RECOVERED);
    assert((delivered == std::vector<std::uint64_t>{10, 11, 12, 13}));
    assert(tracker.expected_sequence() == 14);
    assert(tracker.state() == net::SessionSequenceState::Closed);
    assert(tracker.stats().controls_in_order == 2);
    assert(tracker.stats().controls_stale == 1);
    assert(tracker.stats().control_gaps == 2);
    assert(tracker.stats().messages_lost == 3);
}

void test_control_gap_connects_to_buffered_live_data() {
    Recovery recovery;
    recovery.behavior = Recovery::Behavior::FailImmediately;
    net::SequenceTracker tracker(
        recovery, {}, net::RecoveryFailureMode::Quarantine, {2, 8});
    std::vector<std::uint64_t> delivered;
    const net::ReplayMessageHandler handler =
        [&](std::uint64_t sequence, const std::uint8_t*, std::uint16_t) {
            delivered.push_back(sequence);
            return true;
        };
    const std::uint8_t payload = 1;
    assert(tracker.on_control("SESSION002", 100, false, handler) ==
           net::SequenceEvent::CONTROL_IN_ORDER);
    assert(tracker.on_control("SESSION002", 102, false, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);
    assert(tracker.on_live_message(
               "SESSION002", 102, &payload, 1, handler) ==
           net::SequenceEvent::RECOVERY_PENDING);

    recovery.behavior = Recovery::Behavior::Complete;
    assert(tracker.retry_recovery(handler) ==
           net::SequenceEvent::GAP_RECOVERED);
    assert((delivered == std::vector<std::uint64_t>{100, 101, 102}));
    assert(tracker.expected_sequence() == 103);
    assert(tracker.state() == net::SessionSequenceState::Active);
}

}  // namespace

int main() {
    test_complete_range_is_staged_before_delivery();
    test_incomplete_and_out_of_order_ranges_never_deliver();
    test_recovery_limits_are_enforced_before_partial_delivery();
    test_best_effort_state_is_sticky();
    test_downstream_rejection_cannot_complete_recovery();
    test_session_identity_capacity_and_isolation();
    test_complete_rebuild_replaces_sequences_without_resetting_history();
    test_identity_mismatch_and_close_are_terminal();
    test_live_messages_buffer_until_controlled_retry();
    test_late_live_message_can_close_gap_without_second_provider_call();
    test_live_buffer_saturation_and_conflict_quarantine();
    test_retry_delivery_rejection_is_terminal();
    test_buffered_metadata_is_visible_only_during_live_drain();
    test_control_sequence_contract_and_deferred_close();
    test_control_gap_connects_to_buffered_live_data();
    return 0;
}
