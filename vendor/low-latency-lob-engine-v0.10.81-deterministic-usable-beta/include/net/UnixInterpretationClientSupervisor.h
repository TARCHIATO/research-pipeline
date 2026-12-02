#ifndef NET_UNIX_INTERPRETATION_CLIENT_SUPERVISOR_H
#define NET_UNIX_INTERPRETATION_CLIENT_SUPERVISOR_H

#include <cstdint>
#include <iosfwd>

#include "core/InterpretationReconnectPolicy.h"
#include "net/UnixInterpretationRecoveryClient.h"

namespace net {

enum class UnixInterpretationSupervisorError : std::uint8_t {
    None,
    InvalidState,
    ConnectFailed,
    SessionFailed,
    ReconnectExhausted,
    Stopped,
};

struct UnixInterpretationSupervisorStats final {
    std::uint64_t ticks = 0;
    std::uint64_t connection_attempts = 0;
    std::uint64_t connections = 0;
    std::uint64_t connect_failures = 0;
    std::uint64_t disconnects = 0;
    std::uint64_t terminal_failures = 0;
    UnixRecoveryClientStats recovery{};
};

struct UnixInterpretationSupervisorTick final {
    core::interpretation::ReconnectDecision lifecycle{};
    UnixRecoveryPollResult session{};
    UnixRecoveryHeartbeatResult heartbeat{};
    UnixInterpretationSupervisorError error =
        UnixInterpretationSupervisorError::None;
    bool connect_attempted = false;
    bool connected = false;
    bool polled = false;
    bool disconnected = false;
    bool heartbeat_attempted = false;
    bool terminal = false;
};

struct UnixInterpretationLivenessStatus final {
    std::uint64_t last_heartbeat_ns = 0;
    std::uint64_t next_heartbeat_ns = 0;
    std::uint64_t last_server_kinetic_sequence = 0;
};

// Long-running owner for successive local client generations. tick() never
// sleeps: callers supply monotonic time and choose their own event loop.
class UnixInterpretationClientSupervisor final {
public:
    struct Config final {
        UnixInterpretationRecoveryClient::Config client{};
        core::interpretation::InterpretationReconnectPolicy::Config reconnect{};
        std::uint64_t heartbeat_interval_ns = 1'000'000'000;
        std::uint32_t heartbeat_timeout_ms = 1000;
    };

    explicit UnixInterpretationClientSupervisor(Config config);
    ~UnixInterpretationClientSupervisor();

    UnixInterpretationClientSupervisor(
        const UnixInterpretationClientSupervisor&) = delete;
    UnixInterpretationClientSupervisor& operator=(
        const UnixInterpretationClientSupervisor&) = delete;

    [[nodiscard]] UnixInterpretationSupervisorTick start(
        std::uint64_t now_ns);
    [[nodiscard]] UnixInterpretationSupervisorTick tick(
        std::uint64_t now_ns, std::uint32_t poll_timeout_ms = 0);
    void stop() noexcept;

    [[nodiscard]] const core::interpretation::ReconnectStatus& lifecycle_status()
        const noexcept {
        return lifecycle_.status();
    }
    [[nodiscard]] bool connected() const noexcept {
        return lifecycle_.status().state ==
                   core::interpretation::ReconnectState::Connected &&
               client_.is_open();
    }
    [[nodiscard]] bool ready() const noexcept {
        return connected() &&
               client_.recovery_status().state ==
                   core::interpretation::RecoveryState::Live &&
               client_.delivery_ready();
    }
    [[nodiscard]] UnixInterpretationSupervisorStats stats() const noexcept;
    [[nodiscard]] const UnixInterpretationLivenessStatus& liveness_status()
        const noexcept {
        return liveness_;
    }
    void render_prometheus(std::ostream& output) const;
    [[nodiscard]] const UnixInterpretationRecoveryClient& client()
        const noexcept {
        return client_;
    }

private:
    [[nodiscard]] UnixInterpretationSupervisorTick attempt_connect(
        std::uint64_t now_ns, UnixInterpretationSupervisorTick result);
    [[nodiscard]] UnixInterpretationSupervisorTick disconnect_generation(
        std::uint64_t now_ns, UnixInterpretationSupervisorTick result);
    void account_generation() noexcept;
    static void add_recovery_stats(
        UnixRecoveryClientStats& destination,
        const UnixRecoveryClientStats& source) noexcept;
    [[nodiscard]] static std::uint64_t saturating_add(
        std::uint64_t left, std::uint64_t right) noexcept;

    Config config_;
    UnixInterpretationRecoveryClient client_;
    core::interpretation::InterpretationReconnectPolicy lifecycle_;
    UnixInterpretationSupervisorStats stats_{};
    UnixInterpretationLivenessStatus liveness_{};
    bool generation_accounted_ = true;
};

}  // namespace net

#endif
