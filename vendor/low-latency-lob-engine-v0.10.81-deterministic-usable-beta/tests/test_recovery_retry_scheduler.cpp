#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <string_view>

#include "net/RecoveryRetryScheduler.h"

namespace {

using Scheduler = net::RecoveryRetryScheduler;

void test_exponential_schedule_and_recovery() {
    Scheduler scheduler({2, 3, 10, 40, 100});
    assert(scheduler.observe_pending("SESSION001", 100) ==
           Scheduler::ObserveResult::Scheduled);
    assert(scheduler.observe_pending("SESSION001", 101) ==
           Scheduler::ObserveResult::AlreadyScheduled);

    std::uint32_t calls = 0;
    const auto retry = [&](std::string_view session) {
        assert(session == "SESSION001");
        ++calls;
        return calls == 3 ? net::SequenceEvent::GAP_RECOVERED
                          : net::SequenceEvent::RECOVERY_PENDING;
    };
    assert(scheduler.tick(109, retry).attempts == 0);
    auto result = scheduler.tick(110, retry);
    assert(result.attempts == 1 && result.still_pending == 1);
    assert(scheduler.tick(129, retry).attempts == 0);
    result = scheduler.tick(130, retry);
    assert(result.attempts == 1 && result.still_pending == 1);
    assert(scheduler.tick(169, retry).attempts == 0);
    result = scheduler.tick(170, retry);
    assert(result.attempts == 1 && result.recovered == 1);
    assert(!scheduler.has_pending() && calls == 3);
    assert(scheduler.stats().retry_attempts == 3);
    assert(scheduler.stats().recovered_sessions == 1);
}

void test_attempt_and_elapsed_budgets_are_terminal() {
    Scheduler attempts({1, 2, 10, 20, 100});
    assert(attempts.observe_pending("SESSION001", 0) ==
           Scheduler::ObserveResult::Scheduled);
    const auto pending = [](std::string_view) {
        return net::SequenceEvent::RECOVERY_PENDING;
    };
    assert(attempts.tick(10, pending).still_pending == 1);
    const auto exhausted = attempts.tick(30, pending);
    assert(exhausted.budgets_exhausted == 1 && exhausted.failed());
    assert(!attempts.has_pending());
    assert(attempts.observe_pending("SESSION001", 31) ==
           Scheduler::ObserveResult::Blocked);

    Scheduler elapsed({1, 5, 10, 20, 15});
    assert(elapsed.observe_pending("SESSION002", 100) ==
           Scheduler::ObserveResult::Scheduled);
    assert(elapsed.tick(110, pending).still_pending == 1);
    std::uint32_t calls = 0;
    const auto too_late = elapsed.tick(
        130, [&](std::string_view) {
            ++calls;
            return net::SequenceEvent::GAP_RECOVERED;
        });
    assert(too_late.budgets_exhausted == 1 && calls == 0);
}

void test_terminal_failure_capacity_and_validation() {
    Scheduler scheduler({1, 2, 1, 2, 10});
    assert(scheduler.observe_pending("", 0) ==
           Scheduler::ObserveResult::InvalidSession);
    assert(scheduler.observe_pending("SESSION001X", 0) ==
           Scheduler::ObserveResult::InvalidSession);
    assert(scheduler.observe_pending("SESSION001", 0) ==
           Scheduler::ObserveResult::Scheduled);
    assert(scheduler.observe_pending("SESSION002", 0) ==
           Scheduler::ObserveResult::CapacityExceeded);
    const auto failed = scheduler.tick(
        1, [](std::string_view) {
            return net::SequenceEvent::RECOVERY_FAILED;
        });
    assert(failed.terminal_failures == 1 && failed.failed());
    assert(scheduler.stats().capacity_exhaustions == 1);
    assert(scheduler.stats().terminal_failures == 1);

    Scheduler throwing({1, 1, 1, 1, 2});
    assert(throwing.observe_pending("SESSION003", 0) ==
           Scheduler::ObserveResult::Scheduled);
    const auto exception = throwing.tick(
        1, [](std::string_view) -> net::SequenceEvent {
            throw std::runtime_error("delivery failed");
        });
    assert(exception.terminal_failures == 1 && !throwing.has_pending());

    bool rejected = false;
    try {
        Scheduler invalid({0, 0, 0, 0, 0});
        (void)invalid;
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    assert(rejected);
}

}  // namespace

int main() {
    test_exponential_schedule_and_recovery();
    test_attempt_and_elapsed_budgets_are_terminal();
    test_terminal_failure_capacity_and_validation();
    return 0;
}
