#pragma once
#include "research/clocks.hpp"
#include "research/session.hpp"
namespace research {
struct Wakeup final {
    Status status{Status::ok};
    Time now{}, scheduled{};
    Duration lateness{};
    bool due{};
};
// Single owner: poll before admitting the next bounded input batch. The sink
// commits a timer before returning; an exception permanently poisons this pump.
// No thread, allocation or OS clock read in the kernel.
class WakeupPump final {
    MonotonicTimeline timeline_;
    Duration heartbeat_{};
    Time heartbeat_due_{};
    bool poisoned_{};

  public:
    WakeupPump(Time raw, Time logical, Duration heartbeat);
    [[nodiscard]] Result<Time> next(const SessionEngine&) const noexcept;
    template <class Sink>
    [[nodiscard]] Wakeup poll(Time raw, const SessionEngine& core, Sink&& timer_sink,
                              Result<Time> dependency = {}) {
        if (poisoned_)
            return {Status::wrong_state};
        const auto sampled = timeline_.sample(raw);
        if (!sampled) {
            poisoned_ = true;
            return {sampled.status};
        }
        auto planned = next(core);
        if (dependency && planned && dependency.value.value < planned.value.value)
            planned = dependency;
        if (!planned || sampled.value.value < core.now().value) {
            poisoned_ = true;
            return {planned ? Status::incompatible : planned.status};
        }
        Wakeup out{Status::ok,
                   sampled.value,
                   planned.value,
                   {},
                   sampled.value.value >= planned.value.value};
        if (!out.due)
            return out;
        out.lateness = {out.now.value - out.scheduled.value};
        const auto before = core.sequence();
        try {
            timer_sink(out.now);
            if (core.now() != out.now || core.sequence() <= before ||
                !core.last_outcome().consumed) {
                poisoned_ = true;
                out.status = Status::conflict;
                return out;
            }
        } catch (...) {
            poisoned_ = true;
            throw;
        }
        // Rebase the heartbeat on this committed wake: no loop over missed ticks.
        if (out.now.value > UINT64_MAX - heartbeat_.value) {
            poisoned_ = true;
            out.status = Status::overflow;
            return out;
        }
        heartbeat_due_ = {out.now.value + heartbeat_.value};
        return out;
    }
};
} // namespace research
