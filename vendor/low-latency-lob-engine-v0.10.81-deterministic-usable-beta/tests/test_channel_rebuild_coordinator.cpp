#include <cassert>
#include <stdexcept>

#include "core/ChannelRebuildCoordinator.h"

namespace {

core::StateDigest digest(std::uint8_t marker) {
    core::StateDigest value{};
    value.bytes[0] = marker;
    return value;
}

net::SessionIdentityGuard replacement_guard(bool clean_close = false) {
    net::SessionIdentityGuard guard{"SESSION001"};
    if (clean_close) assert(guard.mark_closed("SESSION001"));
    assert(guard.observe("SESSION002") ==
           net::SessionIdentityGuard::Event::ReplacementDetected);
    return guard;
}

void test_verified_rebuild_issues_atomic_commit_ticket() {
    auto guard = replacement_guard(true);
    core::ChannelRebuildCoordinator coordinator{{10, 1'000}};
    assert(coordinator.request(guard, 100) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(coordinator.request(guard, 101) ==
           core::ChannelRebuildCoordinator::RequestResult::AlreadyRequested);
    assert(coordinator.begin(50, 110) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.record_batch(50, 2, 120) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.record_batch(52, 3, 130) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.complete_source(55, 140) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.verify(55, true, true, digest(7)) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);

    bool swapped = false;
    const auto committed = coordinator.commit(
        guard, [&](const core::ChannelRebuildCoordinator::CommitTicket& ticket) {
            assert(ticket.generation == 1);
            assert(ticket.previous_session == "SESSION001");
            assert(ticket.replacement_session == "SESSION002");
            assert(ticket.first_sequence == 50);
            assert(ticket.next_sequence == 55);
            assert(ticket.message_count == 5);
            assert(ticket.digest == digest(7));
            assert(ticket.followed_clean_close);
            swapped = true;
            return true;
        });
    assert(committed ==
           core::ChannelRebuildCoordinator::CommitResult::Committed);
    assert(swapped);
    assert(coordinator.state() ==
           core::ChannelRebuildCoordinator::State::Committed);
    assert(guard.current_session() == "SESSION002");
    assert(guard.candidate_session().empty());
    assert(coordinator.stats().messages_staged == 5);
    assert(coordinator.stats().commits == 1);
}

void test_noncontiguous_or_oversized_source_fails_sticky() {
    auto guard = replacement_guard();
    core::ChannelRebuildCoordinator noncontiguous{{4, 1'000}};
    assert(noncontiguous.request(guard, 0) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(noncontiguous.begin(10, 0) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(noncontiguous.record_batch(11, 1, 1) ==
           core::ChannelRebuildCoordinator::StepResult::NonContiguous);
    assert(noncontiguous.state() ==
           core::ChannelRebuildCoordinator::State::Failed);
    assert(noncontiguous.last_failure() ==
           core::ChannelRebuildCoordinator::Failure::NonContiguous);
    assert(guard.current_session() == "SESSION001");

    auto second_guard = replacement_guard();
    core::ChannelRebuildCoordinator oversized{{2, 1'000}};
    assert(oversized.request(second_guard, 0) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(oversized.begin(1, 0) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(oversized.record_batch(1, 3, 1) ==
           core::ChannelRebuildCoordinator::StepResult::CapacityExceeded);
    assert(oversized.last_failure() ==
           core::ChannelRebuildCoordinator::Failure::CapacityExceeded);
}

void test_deadline_position_and_verification_evidence_are_strict() {
    auto deadline_guard = replacement_guard();
    core::ChannelRebuildCoordinator deadline{{10, 5}};
    assert(deadline.request(deadline_guard, 10) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(deadline.begin(1, 16) ==
           core::ChannelRebuildCoordinator::StepResult::DeadlineExceeded);

    auto active_deadline_guard = replacement_guard();
    core::ChannelRebuildCoordinator active_deadline{{10, 5}};
    assert(active_deadline.request(active_deadline_guard, 10) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(active_deadline.begin(1, 10) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(active_deadline.check_deadline(15) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(active_deadline.check_deadline(16) ==
           core::ChannelRebuildCoordinator::StepResult::DeadlineExceeded);

    auto position_guard = replacement_guard();
    core::ChannelRebuildCoordinator position;
    assert(position.request(position_guard, 0) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(position.begin(100, 0) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(position.record_batch(100, 2, 1) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(position.complete_source(103, 2) ==
           core::ChannelRebuildCoordinator::StepResult::PositionMismatch);

    auto evidence_guard = replacement_guard();
    core::ChannelRebuildCoordinator evidence;
    assert(evidence.request(evidence_guard, 0) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(evidence.begin(5, 0) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(evidence.record_batch(5, 1, 1) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(evidence.complete_source(6, 2) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(evidence.verify(6, false, true, digest(1)) ==
           core::ChannelRebuildCoordinator::StepResult::InvalidEvidence);
}

void test_swap_rejection_is_retryable_but_exception_is_terminal() {
    auto guard = replacement_guard();
    core::ChannelRebuildCoordinator coordinator;
    assert(coordinator.request(guard, 0) ==
           core::ChannelRebuildCoordinator::RequestResult::Started);
    assert(coordinator.begin(1, 0) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.record_batch(1, 1, 1) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.complete_source(2, 2) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.verify(2, true, true, digest(2)) ==
           core::ChannelRebuildCoordinator::StepResult::Accepted);
    assert(coordinator.commit(guard, [](const auto&) { return false; }) ==
           core::ChannelRebuildCoordinator::CommitResult::SwapRejected);
    assert(coordinator.state() ==
           core::ChannelRebuildCoordinator::State::Verified);
    assert(guard.current_session() == "SESSION001");
    assert(coordinator.commit(guard, [](const auto&) -> bool {
               throw std::runtime_error("swap failed");
           }) == core::ChannelRebuildCoordinator::CommitResult::SwapException);
    assert(coordinator.state() ==
           core::ChannelRebuildCoordinator::State::Failed);
    assert(guard.current_session() == "SESSION001");
}

}  // namespace

int main() {
    test_verified_rebuild_issues_atomic_commit_ticket();
    test_noncontiguous_or_oversized_source_fails_sticky();
    test_deadline_position_and_verification_evidence_are_strict();
    test_swap_rejection_is_retryable_but_exception_is_terminal();
    return 0;
}
