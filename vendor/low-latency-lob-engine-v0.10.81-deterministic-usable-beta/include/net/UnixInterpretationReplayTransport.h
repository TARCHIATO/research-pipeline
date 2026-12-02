#ifndef NET_UNIX_INTERPRETATION_REPLAY_TRANSPORT_H
#define NET_UNIX_INTERPRETATION_REPLAY_TRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/InterpretationProtocol.h"
#include "core/InterpretationReplayHistory.h"

namespace net {

enum class UnixReplayError : std::uint8_t {
    None,
    InvalidPath,
    Socket,
    Bind,
    Permission,
    Listen,
    Accept,
    Connect,
    Io,
    PeerClosed,
    InvalidRequest,
    InvalidResponse,
    Provider,
    Timeout,
    Backpressure,
    Closed,
};

struct UnixInterpretationReplayStats final {
    std::uint64_t requests_received = 0;
    std::uint64_t batches_served = 0;
    std::uint64_t frames_queued = 0;
    std::uint64_t frames_sent = 0;
    std::uint64_t responses_queued = 0;
    std::uint64_t responses_sent = 0;
    std::uint64_t unavailable_requests = 0;
    std::uint64_t malformed_requests = 0;
    std::uint64_t clients_accepted = 0;
    std::uint64_t clients_closed = 0;
    std::uint64_t backpressure_disconnects = 0;
};

// One request is served per private connection. The response is followed by
// the complete retained event range, then the server closes the connection.
class UnixInterpretationReplayServer final {
public:
    using Provider = std::function<core::interpretation::ReplayHistoryRangeResult(
        std::uint64_t)>;

    struct Config final {
        std::string path;
        std::uint32_t socket_mode = 0600;
        std::size_t maximum_pending_bytes = 8u * 1024u * 1024u;
        std::size_t maximum_input_bytes =
            core::interpretation::ProtocolCodec::maximum_frame_size;
    };

    explicit UnixInterpretationReplayServer(Config config);
    ~UnixInterpretationReplayServer();

    UnixInterpretationReplayServer(const UnixInterpretationReplayServer&) = delete;
    UnixInterpretationReplayServer& operator=(
        const UnixInterpretationReplayServer&) = delete;

    [[nodiscard]] bool open();
    [[nodiscard]] bool service(const Provider& provider);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return listener_fd_ != -1; }
    [[nodiscard]] bool client_connected() const noexcept {
        return client_fd_ != -1;
    }
    [[nodiscard]] const std::string& last_error() const noexcept {
        return last_error_;
    }
    [[nodiscard]] UnixReplayError last_error_code() const noexcept {
        return last_error_code_;
    }
    [[nodiscard]] const UnixInterpretationReplayStats& stats() const noexcept {
        return stats_;
    }

private:
    struct PendingFrame final {
        std::vector<std::uint8_t> bytes;
        std::size_t offset = 0;
        bool response = false;
    };

    bool set_nonblocking(int fd) noexcept;
    bool accept_client() noexcept;
    bool read_client(const Provider& provider) noexcept;
    bool flush_client() noexcept;
    void close_client() noexcept;
    void set_error(UnixReplayError code, const char* message) noexcept;

    Config config_;
    int listener_fd_ = -1;
    int client_fd_ = -1;
    bool owns_socket_path_ = false;
    bool close_after_flush_ = false;
    std::string last_error_;
    UnixReplayError last_error_code_ = UnixReplayError::None;
    std::vector<std::uint8_t> input_;
    std::deque<PendingFrame> pending_;
    std::size_t pending_bytes_ = 0;
    UnixInterpretationReplayStats stats_{};
};

struct UnixInterpretationReplayResult final {
    core::interpretation::InterpretationControlResponse response{};
    std::vector<std::vector<std::uint8_t>> frames;
};

class UnixInterpretationReplayClient final {
public:
    struct Config final {
        std::string path;
        std::size_t maximum_response_bytes = 8u * 1024u * 1024u;
    };

    explicit UnixInterpretationReplayClient(Config config);
    ~UnixInterpretationReplayClient();

    UnixInterpretationReplayClient(const UnixInterpretationReplayClient&) = delete;
    UnixInterpretationReplayClient& operator=(
        const UnixInterpretationReplayClient&) = delete;

    [[nodiscard]] bool connect();
    [[nodiscard]] std::optional<UnixInterpretationReplayResult> request(
        const core::interpretation::InterpretationControlRequest& request,
        std::uint32_t timeout_ms = 1000);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return fd_ != -1; }
    [[nodiscard]] const std::string& last_error() const noexcept {
        return last_error_;
    }
    [[nodiscard]] UnixReplayError last_error_code() const noexcept {
        return last_error_code_;
    }

private:
    bool set_nonblocking(int fd) noexcept;
    bool wait(short events, std::uint64_t deadline_ns) noexcept;
    void set_error(UnixReplayError code, const char* message) noexcept;

    Config config_;
    int fd_ = -1;
    std::string last_error_;
    UnixReplayError last_error_code_ = UnixReplayError::None;
    std::vector<std::uint8_t> input_;
};

}  // namespace net

#endif
