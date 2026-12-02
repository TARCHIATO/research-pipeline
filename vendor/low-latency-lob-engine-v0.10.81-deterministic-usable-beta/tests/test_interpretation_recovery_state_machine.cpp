#include <cassert>
#include <iostream>

#include "core/InterpretationRecoveryStateMachine.h"

namespace {

using namespace core::interpretation;

InterpretationControlResponse acknowledgement(std::uint64_t sequence) {
    InterpretationControlResponse response{};
    response.request_id = 1;
    response.status = ControlResponseStatus::Ok;
    response.server_kinetic_sequence = sequence + 5;
    response.acknowledged_kinetic_sequence = sequence;
    return response;
}

void test_initial_snapshot_gap_replay_and_ack() {
    InterpretationRecoveryStateMachine machine;
    ConsumerStatus consumer{};
    consumer.state = ConsumerState::Snapshot;
    assert(machine.observe_stream({}, consumer).action == RecoveryAction::None);
    consumer.state = ConsumerState::Live;
    consumer.last_kinetic_sequence = 10;
    auto decision = machine.observe_stream({}, consumer);
    assert(decision.action == RecoveryAction::Acknowledge && decision.sequence == 10);
    assert(machine.observe_acknowledgement(acknowledgement(10)).action ==
           RecoveryAction::None);
    assert(machine.status().state == RecoveryState::Live);

    StreamConsumeResult gap{};
    gap.resync_required = true;
    consumer.state = ConsumerState::ResyncRequired;
    consumer.last_kinetic_sequence = 14;
    decision = machine.observe_stream(gap, consumer);
    assert(decision.action == RecoveryAction::RequestReplay &&
           decision.sequence == 14);
    assert(machine.mark_replay_started().action == RecoveryAction::None);
    ReplayConsumeResult replay{};
    replay.recovered = true;
    replay.frames_applied = 3;
    consumer.state = ConsumerState::Live;
    consumer.last_kinetic_sequence = 17;
    decision = machine.observe_replay(replay, consumer);
    assert(decision.action == RecoveryAction::Acknowledge &&
           decision.sequence == 17);
    assert(machine.observe_acknowledgement(acknowledgement(17)).action ==
           RecoveryAction::None);
    assert(machine.status().state == RecoveryState::Live);
    assert(machine.status().replay_attempts == 1 &&
           machine.status().replay_successes == 1 &&
           machine.status().acknowledgements == 2);
}

void test_snapshot_fallback() {
    InterpretationRecoveryStateMachine machine({false});
    ConsumerStatus consumer{};
    consumer.state = ConsumerState::ResyncRequired;
    consumer.last_kinetic_sequence = 30;
    StreamConsumeResult gap{};
    gap.resync_required = true;
    assert(machine.observe_stream(gap, consumer).action ==
           RecoveryAction::RequestReplay);
    assert(machine.mark_replay_started().action == RecoveryAction::None);
    ReplayConsumeResult unavailable{};
    unavailable.error = ConsumerError::ReplayUnavailable;
    unavailable.snapshot_required = true;
    auto decision = machine.observe_replay(unavailable, consumer);
    assert(decision.action == RecoveryAction::RequestSnapshot);
    assert(machine.mark_snapshot_request_started().action == RecoveryAction::None);
    InterpretationControlResponse accepted{};
    accepted.request_id = 2;
    accepted.status = ControlResponseStatus::ResyncRequired;
    accepted.resync_required = true;
    assert(machine.observe_snapshot_request(accepted).action ==
           RecoveryAction::None);
    assert(machine.status().state == RecoveryState::AwaitingSnapshot);
    consumer.state = ConsumerState::Live;
    consumer.last_kinetic_sequence = 50;
    decision = machine.observe_stream({}, consumer);
    assert(decision.action == RecoveryAction::Acknowledge &&
           decision.sequence == 50);
    assert(machine.status().snapshot_fallbacks == 1);
    assert(machine.status().snapshots_completed == 1);
}

void test_fail_closed_transitions() {
    InterpretationRecoveryStateMachine invalid({false});
    const auto decision = invalid.mark_replay_started();
    assert(decision.action == RecoveryAction::Stop);
    assert(decision.error == RecoveryError::InvalidTransition);
    assert(invalid.status().state == RecoveryState::Failed);

    InterpretationRecoveryStateMachine stream_failure({false});
    StreamConsumeResult fatal{};
    fatal.fatal = true;
    assert(stream_failure.observe_stream(fatal, {}).error ==
           RecoveryError::StreamFailed);
    assert(stream_failure.status().failures == 1);
    stream_failure.close();
    assert(stream_failure.status().state == RecoveryState::Closed);
}

}  // namespace

int main() {
    test_initial_snapshot_gap_replay_and_ack();
    test_snapshot_fallback();
    test_fail_closed_transitions();
    std::cout << "Interpretation recovery state-machine tests passed\n";
    return 0;
}
