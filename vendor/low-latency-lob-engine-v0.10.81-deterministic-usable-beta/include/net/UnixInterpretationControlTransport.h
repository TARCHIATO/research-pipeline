#ifndef NET_UNIX_INTERPRETATION_CONTROL_TRANSPORT_H
#define NET_UNIX_INTERPRETATION_CONTROL_TRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/InterpretationProtocol.h"

namespace net {

enum class UnixControlError : std::uint8_t {
    None,
    InvalidPath,
    AlreadyOpen,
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
    Handler,
    Timeout,
    Backpressure,
    Closed,
};

struct UnixInterpretationControlStats final {
    std::uint64_t requests_received = 0;
    std::uint64_t responses_queued = 0;
    std::uint64_t responses_sent = 0;
    std::uint64_t clients_accepted = 0;
    std::uint64_t clients_closed = 0;
    std::uint64_t malformed_requests = 0;
    std::uint64_t handler_failures = 0;
    std::uint64_t backpressure_disconnects = 0;
};

// One-owner, one-client private control endpoint. The handler runs only from
// service(), so callers can bind it to the runtime owner thread and keep
// control actions outside the market-data hot path.
class UnixInterpretationControlServer final {
public:
    using Handler = std::function<std::optional<
        core::interpretation::InterpretationControlResponse>(
        const core::interpretation::InterpretationControlRequest&)>;

    struct Config final {
        std::string path;
        std::uint32_t socket_mode = 0600;
        std::size_t maximum_pending_bytes = 64u * 1024u;
        std::size_t maximum_input_bytes =
            core::interpretation::ProtocolCodec::maximum_frame_size;
    };

    explicit UnixInterpretationControlServer(Config config);
    ~UnixInterpretationControlServer();

    UnixInterpretationControlServer(const UnixInterpretationControlServer&) = delete;
    UnixInterpretationControlServer& operator=(
        const UnixInterpretationControlServer&) = delete;

    [[nodiscard]] bool open();
    [[nodiscard]] bool service(const Handler& handler);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return listener_fd_ != -1; }
    [[nodiscard]] bool client_connected() const noexcept {
        return client_fd_ != -1;
    }
    [[nodiscard]] const std::string& last_error() const noexcept {
        return last_error_;
    }
    [[nodiscard]] UnixControlError last_error_code() const noexcept {
        return last_error_code_;
    }
    [[nodiscard]] const UnixInterpretationControlStats& stats() const noexcept {
        return stats_;
    }

private:
    struct PendingFrame final {
        std::vector<std::uint8_t> bytes;
        std::size_t offset = 0;
    };

    bool set_nonblocking(int fd) noexcept;
    bool accept_client() noexcept;
    bool read_client(const Handler& handler) noexcept;
    bool flush_client() noexcept;
    void close_client() noexcept;
    void set_error(UnixControlError code, const char* message) noexcept;

    Config config_;
    int listener_fd_ = -1;
    int client_fd_ = -1;
    bool owns_socket_path_ = false;
    std::string last_error_;
    UnixControlError last_error_code_ = UnixControlError::None;
    std::vector<std::uint8_t> input_;
    std::deque<PendingFrame> pending_;
    std::size_t pending_bytes_ = 0;
    UnixInterpretationControlStats stats_{};
};

// Synchronous request/response helper for local tools and tests. The socket
// itself remains non-blocking; every I/O wait is bounded by timeout_ms.
class UnixInterpretationControlClient final {
public:
    struct Config final {
        std::string path;
        std::size_t maximum_response_bytes =
            core::interpretation::ProtocolCodec::maximum_frame_size;
    };

    explicit UnixInterpretationControlClient(Config config);
    ~UnixInterpretationControlClient();

    UnixInterpretationControlClient(const UnixInterpretationControlClient&) = delete;
    UnixInterpretationControlClient& operator=(
        const UnixInterpretationControlClient&) = delete;

    [[nodiscard]] bool connect();
    [[nodiscard]] std::optional<
        core::interpretation::InterpretationControlResponse>
    request(const core::interpretation::InterpretationControlRequest& request,
            std::uint32_t timeout_ms = 1000);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return fd_ != -1; }
    [[nodiscard]] const std::string& last_error() const noexcept {
        return last_error_;
    }
    [[nodiscard]] UnixControlError last_error_code() const noexcept {
        return last_error_code_;
    }

private:
    bool set_nonblocking(int fd) noexcept;
    bool wait(short events, std::uint64_t deadline_ns) noexcept;
    void set_error(UnixControlError code, const char* message) noexcept;

    Config config_;
    int fd_ = -1;
    std::string last_error_;
    UnixControlError last_error_code_ = UnixControlError::None;
    std::vector<std::uint8_t> input_;
};

}  // namespace net

#endif
