#ifndef NET_UNIX_INTERPRETATION_RECOVERY_CLIENT_H
#define NET_UNIX_INTERPRETATION_RECOVERY_CLIENT_H

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/InterpretationRecoveryStateMachine.h"
#include "net/UnixInterpretationControlTransport.h"
#include "net/UnixInterpretationReplayTransport.h"
#include "net/UnixInterpretationTransport.h"

namespace net {

enum class UnixRecoveryClientError : std::uint8_t {
    None,
    InvalidConfiguration,
    DataConnectFailed,
    ControlConnectFailed,
    NotConnected,
    StreamFailed,
    ReplayConnectFailed,
    ReplayRequestFailed,
    ReplayApplicationFailed,
    SnapshotRequestFailed,
    AcknowledgementFailed,
    HeartbeatFailed,
    HeartbeatInvalidResponse,
    ProducerResynchronizationRequired,
    InvalidState,
    Closed,
};

struct UnixRecoveryClientStats final {
    std::uint64_t polls = 0;
    std::uint64_t replay_requests = 0;
    std::uint64_t replay_transport_failures = 0;
    std::uint64_t replay_successes = 0;
    std::uint64_t replay_frames_applied = 0;
    std::uint64_t snapshot_fallbacks = 0;
    std::uint64_t snapshot_requests = 0;
    std::uint64_t snapshot_request_failures = 0;
    std::uint64_t snapshots_completed = 0;
    std::uint64_t acknowledgement_requests = 0;
    std::uint64_t acknowledgements = 0;
    std::uint64_t recovery_cycles_completed = 0;
    std::uint64_t live_resumes = 0;
    std::uint64_t duplicate_live_frames_ignored = 0;
    std::uint64_t heartbeat_requests = 0;
    std::uint64_t heartbeat_successes = 0;
    std::uint64_t heartbeat_failures = 0;
    std::uint64_t delivery_failures = 0;
    std::uint64_t failures = 0;
};

struct UnixRecoveryHeartbeatResult final {
    UnixRecoveryClientError error = UnixRecoveryClientError::None;
    std::uint64_t server_kinetic_sequence = 0;
    bool resync_required = false;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == UnixRecoveryClientError::None;
    }
};

struct UnixRecoveryPollResult final {
    core::interpretation::StreamConsumeResult stream{};
    core::interpretation::RecoveryDecision decision{};
    UnixRecoveryClientError error = UnixRecoveryClientError::None;
    bool replay_attempted = false;
    bool recovered = false;
    bool acknowledged = false;
    bool snapshot_required = false;
    bool snapshot_requested = false;
    bool snapshot_completed = false;
    std::uint64_t duplicate_live_frames_ignored = 0;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == UnixRecoveryClientError::None;
    }
};

// Owns one local interpretation session across its data, replay and control
// sockets. Recovery policy remains in InterpretationRecoveryStateMachine;
// this object only executes its transport actions in a bounded sequence.
class UnixInterpretationRecoveryClient final {
public:
    struct Config final {
        std::string data_path;
        std::string control_path;
        std::string replay_path;
        core::interpretation::InterpretationStreamDecoder::Config decoder{};
        std::size_t maximum_replay_response_bytes = 8u * 1024u * 1024u;
        std::uint32_t request_timeout_ms = 1000;
    };

    explicit UnixInterpretationRecoveryClient(Config config);
    ~UnixInterpretationRecoveryClient();

    UnixInterpretationRecoveryClient(
        const UnixInterpretationRecoveryClient&) = delete;
    UnixInterpretationRecoveryClient& operator=(
        const UnixInterpretationRecoveryClient&) = delete;

    [[nodiscard]] bool connect();
    [[nodiscard]] UnixRecoveryPollResult poll(std::uint32_t timeout_ms = 0);
    [[nodiscard]] UnixRecoveryHeartbeatResult heartbeat(
        std::uint32_t timeout_ms = 0);
    void close() noexcept;
    void shutdown() noexcept;

    [[nodiscard]] bool is_open() const noexcept {
        return data_.is_open() && control_.is_open();
    }
    [[nodiscard]] const core::interpretation::RecoveryStatus& recovery_status()
        const noexcept {
        return recovery_.status();
    }
    [[nodiscard]] const core::interpretation::ConsumerStatus& consumer_status()
        const noexcept {
        return data_.decoder().consumer().status();
    }
    [[nodiscard]] const core::interpretation::DeliveryStatus& delivery_status()
        const noexcept {
        return data_.decoder().delivery().status();
    }
    [[nodiscard]] bool delivery_ready() const noexcept {
        const auto& delivery = data_.decoder().delivery();
        const auto* sink = delivery.sink();
        return delivery.status().state ==
                   core::interpretation::DeliveryState::Idle &&
               (sink == nullptr || sink->ready());
    }
    [[nodiscard]] const core::interpretation::InterpretationDeliverySink*
    delivery_sink() const noexcept {
        return data_.decoder().delivery().sink();
    }
    [[nodiscard]] const UnixRecoveryClientStats& stats() const noexcept {
        return stats_;
    }
    [[nodiscard]] UnixRecoveryClientError last_error_code() const noexcept {
        return last_error_code_;
    }
    [[nodiscard]] const std::string& last_error() const noexcept {
        return last_error_;
    }

private:
    [[nodiscard]] std::uint64_t next_request_id() noexcept;
    [[nodiscard]] UnixRecoveryPollResult execute(
        core::interpretation::RecoveryDecision decision,
        UnixRecoveryPollResult result);
    void set_error(UnixRecoveryClientError code, const char* message) noexcept;

    Config config_;
    UnixInterpretationClient data_;
    UnixInterpretationControlClient control_;
    core::interpretation::InterpretationRecoveryStateMachine recovery_;
    std::uint64_t next_request_id_ = 1;
    bool recovery_cycle_active_ = false;
    UnixRecoveryClientError last_error_code_ = UnixRecoveryClientError::None;
    std::string last_error_;
    UnixRecoveryClientStats stats_{};
    bool shutdown_ = false;
};

}  // namespace net

#endif
