#include "research/wakeup.hpp"
#include <stdexcept>
namespace research {
WakeupPump::WakeupPump(Time raw, Time logical, Duration heartbeat)
    : timeline_(raw, logical), heartbeat_(heartbeat) {
    if (heartbeat.value == 0 || logical.value > UINT64_MAX - heartbeat.value)
        throw std::invalid_argument("Invalid monotonic heartbeat");
    heartbeat_due_ = {logical.value + heartbeat.value};
}
Result<Time> WakeupPump::next(const SessionEngine& core) const noexcept {
    if (poisoned_)
        return {{}, Status::wrong_state};
    const auto deadline = core.next_wakeup();
    return {{deadline && deadline.value.value < heartbeat_due_.value ? deadline.value.value
                                                                     : heartbeat_due_.value},
            Status::ok};
}
} // namespace research
