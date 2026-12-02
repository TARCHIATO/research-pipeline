#include "research/parent_cost.hpp"
#include <algorithm>
namespace research {
ParentCostState project_parent_costs(const ParentView& parent, const Account& account,
                                     const Observation& quote, Time now,
                                     const CostRuntimeConfig& config) noexcept {
    ParentCostState out{};
    out.source = config.source;
    out.version = config.version;
    out.parent_id = parent.mandate.id;
    out.evaluated = now;
    out.executed = parent.executed;
    out.live = parent.live;
    out.escrow = parent.escrow;
    out.remaining = parent.remaining;
    out.available = parent.available;
    out.current = account.position;
    if (!config.enabled)
        return out;
    out.status = Status::invalid;
    if (!valid_cost_runtime(config, Mode::parent_execution, {}, config.model.fee_per_asset))
        return out;
    if (parent.mandate.id == 0 || parent.phase != ParentPhase::active) {
        out.status = parent.stop == ParentStop::deadline ? Status::stale : Status::wrong_state;
        return out;
    }
    if (now.value >= parent.mandate.deadline.value) {
        out.status = Status::stale;
        return out;
    }
    out.status = cost_runtime_status(config, now);
    if (out.status != Status::ok)
        return out;
    if (quote.stamp.quality != Quality::valid || quote.stamp.available.value > now.value) {
        out.status = quote.stamp.available.value > now.value ? Status::future : Status::invalid;
        return out;
    }
    out.horizon = {parent.mandate.deadline.value - now.value};
    out.valid_until = {std::min(config.valid_until.value, parent.mandate.deadline.value - 1)};
    std::int64_t remaining{}, committed{};
    if (parent.mandate.quantity.value <= 0 || parent.mandate.quantity.value > max_policy_quantity ||
        parent.executed.value < 0 || parent.live.value < 0 || parent.escrow.value < 0 ||
        parent.remaining.value <= 0 || parent.available.value < 0 ||
        !checked_sub(parent.mandate.quantity.value, parent.executed.value, remaining) ||
        remaining != parent.remaining.value ||
        !checked_add(parent.live.value, parent.escrow.value, committed) || committed > remaining ||
        parent.available.value != remaining - committed ||
        (parent.mandate.side != Side::buy && parent.mandate.side != Side::sell)) {
        out.status = Status::invalid;
        return out;
    }
    const auto signed_remaining = parent.mandate.side == Side::buy ? remaining : -remaining;
    if (!checked_add(account.position.value, signed_remaining, out.terminal.value)) {
        out.status = Status::overflow;
        return out;
    }
    if (out.terminal.value < -max_policy_quantity || out.terminal.value > max_policy_quantity) {
        out.status = Status::infeasible;
        return out;
    }
    // A forced parent has no terminal round trip and no directional preference floor.
    out.costs = resolve_costs(quote, out.horizon, 0, config.model, Mode::parent_execution);
    out.status = out.costs.status;
    if (out.status != Status::ok)
        return out;
    out.projected = project_costs(account.position, out.terminal, out.costs);
    out.status = out.projected.status;
    return out;
}
} // namespace research
