#pragma once

#include <atomic>
#include <cstdint>

namespace kinetic::ipc {

enum class DropCause : std::uint32_t {
    RingFull = 1U,
    InvalidPayload = 2U,
    SessionReset = 3U,
};

enum StateFlags : std::uint32_t {
    StateNone = 0U,
    StateStale = 1U << 0U,
    StateOod = 1U << 1U,
    StateTimeDegraded = 1U << 2U,
    StateNumericInvalid = 1U << 3U,
    StateResyncRequired = 1U << 4U,
    StateShutdown = 1U << 5U,
};

struct EmergencySnapshot final {
    std::uint64_t epoch{};
    std::uint64_t first_lost_sequence{};
    std::uint64_t last_lost_sequence{};
    std::uint64_t dropped_count{};
    DropCause cause{DropCause::RingFull};
};

class ControlBlock final {
public:
    ControlBlock() = default;
    ControlBlock(const ControlBlock&) = delete;
    ControlBlock& operator=(const ControlBlock&) = delete;

    void recordDrop(std::uint64_t sequence, DropCause cause) noexcept;
    void setState(std::uint32_t flags) noexcept;
    void clearState(std::uint32_t flags) noexcept;
    void heartbeat(std::uint64_t tsc) noexcept;

    [[nodiscard]] std::uint32_t stateFlags() const noexcept;
    [[nodiscard]] std::uint64_t heartbeatTsc() const noexcept;
    [[nodiscard]] bool readEmergency(EmergencySnapshot& out) const noexcept;

private:
    // All fields are atomic because this object is read concurrently from
    // another process. The generation makes a multi-field read retryable.
    alignas(64) std::atomic<std::uint64_t> emergency_generation_{0U};
    std::atomic<std::uint64_t> first_lost_sequence_{0U};
    std::atomic<std::uint64_t> last_lost_sequence_{0U};
    std::atomic<std::uint64_t> dropped_count_{0U};
    std::atomic<std::uint32_t> cause_code_{
        static_cast<std::uint32_t>(DropCause::RingFull)};
    alignas(64) std::atomic<std::uint32_t> state_flags_{StateNone};
    alignas(64) std::atomic<std::uint64_t> last_heartbeat_tsc_{0U};
};

}  // namespace kinetic::ipc
