#include "core/InterpretationReconnectPolicy.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace core::interpretation {

InterpretationReconnectPolicy::InterpretationReconnectPolicy()
    : InterpretationReconnectPolicy(Config{}) {}

InterpretationReconnectPolicy::InterpretationReconnectPolicy(Config config)
    : config_(config) {
    if (config_.maximum_attempts == 0 || config_.initial_backoff_ns == 0 ||
        config_.maximum_backoff_ns < config_.initial_backoff_ns ||
        config_.maximum_elapsed_ns < config_.initial_backoff_ns) {
        throw std::invalid_argument("invalid interpretation reconnect bounds");
    }
}

std::uint64_t InterpretationReconnectPolicy::saturating_add(
    std::uint64_t left, std::uint64_t right) noexcept {
    return right > std::numeric_limits<std::uint64_t>::max() - left
        ? std::numeric_limits<std::uint64_t>::max()
        : left + right;
}

std::uint64_t InterpretationReconnectPolicy::saturating_double(
    std::uint64_t value) noexcept {
    return value > std::numeric_limits<std::uint64_t>::max() / 2
        ? std::numeric_limits<std::uint64_t>::max()
        : value * 2;
}

bool InterpretationReconnectPolicy::elapsed_exhausted(
    std::uint64_t now_ns) const noexcept {
    if (now_ns < status_.first_attempt_ns) return false;
    return now_ns - status_.first_attempt_ns >= config_.maximum_elapsed_ns;
}

ReconnectDecision InterpretationReconnectPolicy::invalid() noexcept {
    status_.state = ReconnectState::Exhausted;
    status_.last_error = ReconnectError::InvalidTransition;
    return {ReconnectAction::Stop, status_.last_error, 0};
}

ReconnectDecision InterpretationReconnectPolicy::exhaust(
    ReconnectError error) noexcept {
    status_.state = ReconnectState::Exhausted;
    status_.last_error = error;
    status_.next_attempt_ns = 0;
    ++status_.budget_exhaustions;
    return {ReconnectAction::Stop, error, 0};
}

ReconnectDecision InterpretationReconnectPolicy::schedule(
    std::uint64_t now_ns, ReconnectError reason) noexcept {
    if (status_.consecutive_attempts >= config_.maximum_attempts)
        return exhaust(ReconnectError::AttemptBudgetExhausted);
    if (elapsed_exhausted(now_ns))
        return exhaust(ReconnectError::ElapsedBudgetExhausted);

    status_.state = ReconnectState::Backoff;
    status_.last_error = reason;
    status_.next_attempt_ns = saturating_add(
        now_ns, status_.current_backoff_ns);
    const auto doubled = saturating_double(status_.current_backoff_ns);
    status_.current_backoff_ns = std::min(
        doubled, config_.maximum_backoff_ns);
    ++status_.reconnects_scheduled;
    return {ReconnectAction::None, reason, status_.next_attempt_ns};
}

ReconnectDecision InterpretationReconnectPolicy::start(
    std::uint64_t now_ns) noexcept {
    if (status_.state != ReconnectState::Idle) return invalid();
    status_.state = ReconnectState::Connecting;
    status_.last_error = ReconnectError::None;
    status_.first_attempt_ns = now_ns;
    status_.current_backoff_ns = config_.initial_backoff_ns;
    status_.next_attempt_ns = now_ns;
    status_.consecutive_attempts = 0;
    return {ReconnectAction::Connect, ReconnectError::None, now_ns};
}

ReconnectDecision InterpretationReconnectPolicy::due(
    std::uint64_t now_ns) noexcept {
    if (status_.state == ReconnectState::Stopped)
        return {ReconnectAction::Stop, ReconnectError::Stopped, 0};
    if (status_.state == ReconnectState::Exhausted)
        return {ReconnectAction::Stop, status_.last_error, 0};
    if (status_.state != ReconnectState::Backoff) return {};
    if (elapsed_exhausted(now_ns))
        return exhaust(ReconnectError::ElapsedBudgetExhausted);
    if (now_ns < status_.next_attempt_ns)
        return {ReconnectAction::None, status_.last_error,
                status_.next_attempt_ns};
    status_.state = ReconnectState::Connecting;
    return {ReconnectAction::Connect, ReconnectError::None, now_ns};
}

ReconnectDecision InterpretationReconnectPolicy::observe_connect(
    std::uint64_t now_ns, bool connected) noexcept {
    if (status_.state != ReconnectState::Connecting) return invalid();
    ++status_.connection_attempts;
    ++status_.consecutive_attempts;
    if (!connected) return schedule(now_ns, ReconnectError::ConnectFailed);

    status_.state = ReconnectState::Connected;
    status_.last_error = ReconnectError::None;
    status_.next_attempt_ns = 0;
    status_.current_backoff_ns = config_.initial_backoff_ns;
    status_.consecutive_attempts = 0;
    ++status_.generation;
    ++status_.successful_connections;
    return {};
}

ReconnectDecision InterpretationReconnectPolicy::session_failed(
    std::uint64_t now_ns) noexcept {
    if (status_.state != ReconnectState::Connected) return invalid();
    ++status_.session_failures;
    status_.first_attempt_ns = now_ns;
    status_.current_backoff_ns = config_.initial_backoff_ns;
    status_.consecutive_attempts = 0;
    return schedule(now_ns, ReconnectError::SessionFailed);
}

void InterpretationReconnectPolicy::stop() noexcept {
    status_.state = ReconnectState::Stopped;
    status_.last_error = ReconnectError::Stopped;
    status_.next_attempt_ns = 0;
}

}  // namespace core::interpretation
