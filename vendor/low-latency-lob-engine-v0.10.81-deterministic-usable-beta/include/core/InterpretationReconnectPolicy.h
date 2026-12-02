#ifndef CORE_INTERPRETATION_RECONNECT_POLICY_H
#define CORE_INTERPRETATION_RECONNECT_POLICY_H

#include <cstdint>

namespace core::interpretation {

enum class ReconnectState : std::uint8_t {
    Idle,
    Connecting,
    Connected,
    Backoff,
    Exhausted,
    Stopped,
};

enum class ReconnectAction : std::uint8_t {
    None,
    Connect,
    Stop,
};

enum class ReconnectError : std::uint8_t {
    None,
    ConnectFailed,
    SessionFailed,
    AttemptBudgetExhausted,
    ElapsedBudgetExhausted,
    InvalidTransition,
    Stopped,
};

struct ReconnectDecision final {
    ReconnectAction action = ReconnectAction::None;
    ReconnectError error = ReconnectError::None;
    std::uint64_t due_ns = 0;
};

struct ReconnectStatus final {
    ReconnectState state = ReconnectState::Idle;
    ReconnectError last_error = ReconnectError::None;
    std::uint64_t generation = 0;
    std::uint64_t connection_attempts = 0;
    std::uint64_t successful_connections = 0;
    std::uint64_t reconnects_scheduled = 0;
    std::uint64_t session_failures = 0;
    std::uint64_t budget_exhaustions = 0;
    std::uint64_t first_attempt_ns = 0;
    std::uint64_t next_attempt_ns = 0;
    std::uint64_t current_backoff_ns = 0;
    std::uint32_t consecutive_attempts = 0;
};

// Transport-neutral reconnect timing policy. The caller supplies monotonic
// time and executes Connect actions; this class never sleeps or performs I/O.
class InterpretationReconnectPolicy final {
public:
    struct Config final {
        std::uint32_t maximum_attempts = 5;
        std::uint64_t initial_backoff_ns = 25'000'000;
        std::uint64_t maximum_backoff_ns = 1'000'000'000;
        std::uint64_t maximum_elapsed_ns = 10'000'000'000;
    };

    InterpretationReconnectPolicy();
    explicit InterpretationReconnectPolicy(Config config);

    [[nodiscard]] ReconnectDecision start(std::uint64_t now_ns) noexcept;
    [[nodiscard]] ReconnectDecision due(std::uint64_t now_ns) noexcept;
    [[nodiscard]] ReconnectDecision observe_connect(
        std::uint64_t now_ns, bool connected) noexcept;
    [[nodiscard]] ReconnectDecision session_failed(
        std::uint64_t now_ns) noexcept;
    void stop() noexcept;

    [[nodiscard]] const ReconnectStatus& status() const noexcept {
        return status_;
    }

private:
    [[nodiscard]] ReconnectDecision invalid() noexcept;
    [[nodiscard]] ReconnectDecision exhaust(ReconnectError error) noexcept;
    [[nodiscard]] ReconnectDecision schedule(
        std::uint64_t now_ns, ReconnectError reason) noexcept;
    [[nodiscard]] bool elapsed_exhausted(std::uint64_t now_ns) const noexcept;
    [[nodiscard]] static std::uint64_t saturating_add(
        std::uint64_t left, std::uint64_t right) noexcept;
    [[nodiscard]] static std::uint64_t saturating_double(
        std::uint64_t value) noexcept;

    Config config_;
    ReconnectStatus status_{};
};

}  // namespace core::interpretation

#endif
