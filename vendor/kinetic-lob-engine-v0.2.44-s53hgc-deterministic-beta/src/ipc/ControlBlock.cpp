#include "kinetic/ipc/ControlBlock.h"

namespace kinetic::ipc {

void ControlBlock::recordDrop(const std::uint64_t sequence,
                              const DropCause cause) noexcept {
    const std::uint64_t current =
        emergency_generation_.load(std::memory_order_relaxed);
    emergency_generation_.store(current + 1U, std::memory_order_release);

    const std::uint64_t count = dropped_count_.load(std::memory_order_relaxed);
    if (count == 0U) {
        first_lost_sequence_.store(sequence, std::memory_order_relaxed);
    }
    last_lost_sequence_.store(sequence, std::memory_order_relaxed);
    dropped_count_.store(count + 1U, std::memory_order_relaxed);
    cause_code_.store(static_cast<std::uint32_t>(cause),
                      std::memory_order_relaxed);

    emergency_generation_.store(current + 2U, std::memory_order_release);
    setState(StateResyncRequired);
}

void ControlBlock::setState(const std::uint32_t flags) noexcept {
    state_flags_.fetch_or(flags, std::memory_order_acq_rel);
}

void ControlBlock::clearState(const std::uint32_t flags) noexcept {
    state_flags_.fetch_and(~flags, std::memory_order_acq_rel);
}

void ControlBlock::heartbeat(const std::uint64_t tsc) noexcept {
    last_heartbeat_tsc_.store(tsc, std::memory_order_release);
}

std::uint32_t ControlBlock::stateFlags() const noexcept {
    return state_flags_.load(std::memory_order_acquire);
}

std::uint64_t ControlBlock::heartbeatTsc() const noexcept {
    return last_heartbeat_tsc_.load(std::memory_order_acquire);
}

bool ControlBlock::readEmergency(EmergencySnapshot& out) const noexcept {
    for (unsigned attempt = 0U; attempt != 4U; ++attempt) {
        const std::uint64_t before =
            emergency_generation_.load(std::memory_order_acquire);
        if ((before & 1U) != 0U) {
            continue;
        }

        out.epoch = before / 2U;
        out.first_lost_sequence =
            first_lost_sequence_.load(std::memory_order_relaxed);
        out.last_lost_sequence =
            last_lost_sequence_.load(std::memory_order_relaxed);
        out.dropped_count = dropped_count_.load(std::memory_order_relaxed);
        out.cause = static_cast<DropCause>(
            cause_code_.load(std::memory_order_relaxed));

        const std::uint64_t after =
            emergency_generation_.load(std::memory_order_acquire);
        if (before == after) {
            return true;
        }
    }
    return false;
}

}  // namespace kinetic::ipc
