#include <cassert>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "core/InterpretationReconnectPolicy.h"

namespace {

using namespace core::interpretation;

void test_initial_connect_and_reconnect_generation() {
    InterpretationReconnectPolicy policy({4, 10, 40, 200});
    auto decision = policy.start(100);
    assert(decision.action == ReconnectAction::Connect);
    assert(policy.observe_connect(100, true).action == ReconnectAction::None);
    assert(policy.status().state == ReconnectState::Connected);
    assert(policy.status().generation == 1);

    decision = policy.session_failed(120);
    assert(decision.action == ReconnectAction::None);
    assert(decision.error == ReconnectError::SessionFailed);
    assert(decision.due_ns == 130);
    assert(policy.due(129).action == ReconnectAction::None);
    assert(policy.due(130).action == ReconnectAction::Connect);
    assert(policy.observe_connect(130, true).action == ReconnectAction::None);
    assert(policy.status().generation == 2);
    assert(policy.status().successful_connections == 2);
    assert(policy.status().session_failures == 1);
}

void test_exponential_backoff_and_attempt_budget() {
    InterpretationReconnectPolicy policy({3, 10, 20, 100});
    assert(policy.start(0).action == ReconnectAction::Connect);
    auto decision = policy.observe_connect(0, false);
    assert(decision.due_ns == 10);
    assert(policy.due(10).action == ReconnectAction::Connect);
    decision = policy.observe_connect(10, false);
    assert(decision.due_ns == 30);
    assert(policy.due(30).action == ReconnectAction::Connect);
    decision = policy.observe_connect(30, false);
    assert(decision.action == ReconnectAction::Stop);
    assert(decision.error == ReconnectError::AttemptBudgetExhausted);
    assert(policy.status().connection_attempts == 3);
    assert(policy.status().budget_exhaustions == 1);
}

void test_elapsed_budget_saturation_and_invalid_transitions() {
    InterpretationReconnectPolicy elapsed({5, 10, 20, 15});
    assert(elapsed.start(50).action == ReconnectAction::Connect);
    assert(elapsed.observe_connect(50, false).due_ns == 60);
    assert(elapsed.due(66).error == ReconnectError::ElapsedBudgetExhausted);

    InterpretationReconnectPolicy saturated(
        {2, 10, 20, std::numeric_limits<std::uint64_t>::max()});
    const auto near_max = std::numeric_limits<std::uint64_t>::max() - 5;
    assert(saturated.start(near_max).action == ReconnectAction::Connect);
    assert(saturated.observe_connect(near_max, false).due_ns ==
           std::numeric_limits<std::uint64_t>::max());

    InterpretationReconnectPolicy invalid;
    assert(invalid.observe_connect(0, true).error ==
           ReconnectError::InvalidTransition);
    assert(invalid.status().state == ReconnectState::Exhausted);
    invalid.stop();
    assert(invalid.due(0).error == ReconnectError::Stopped);

    bool rejected = false;
    try {
        InterpretationReconnectPolicy bad({0, 0, 0, 0});
        (void)bad;
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);
}

}  // namespace

int main() {
    test_initial_connect_and_reconnect_generation();
    test_exponential_backoff_and_attempt_budget();
    test_elapsed_budget_saturation_and_invalid_transitions();
    return 0;
}
