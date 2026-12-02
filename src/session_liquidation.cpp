#include "research/session.hpp"
#include <algorithm>
namespace research {
liquidation_schedule::Projection
SessionEngine::project_liquidation(const liquidation_schedule::Assumptions& assumptions,
                                   liquidation_schedule::Workspace& work,
                                   std::span<liquidation_schedule::Step> trace) const noexcept {
    liquidation_schedule::Input in{};
    in.now = now_;
    in.sequence = sequence_;
    in.digest = digest_;
    in.status = config_.risk_control.enabled ? risk_status_at(now_) : Status::unsupported;
    if (in.status == Status::ok && risk_fault_ != Status::ok)
        in.status = risk_fault_;
    if (in.status == Status::ok && epoch_pending())
        in.status = Status::unavailable;
    if (in.status == Status::ok)
        in.status = cost_runtime_status(cost_runtime_, now_);
    if (in.status != Status::ok)
        return liquidation_schedule::project(in, ledger_, assumptions, work, trace);
    in.risk = risk_configuration();
    in.broker = capital_config_;
    in.observation = market_;
    in.inputs = risk_inputs_;
    in.closure_source = config_.accounting.reconciliation_source;
    in.pacing = config_.risk_control.pacing.enabled;
    in.pacer = risk_pacer_;
    in.order_latency = config_.order_latency;
    in.native_interval = config_.native_control.minimum_interval;
    in.reduction_permission = permission_at(now_).may_reduce;
    in.valid_until = risk_until();
    const auto ttl = config_.risk_control.budget.input_ttl.value;
    if (ttl <= UINT64_MAX - market_.stamp.available.value)
        in.valid_until.value = std::min(in.valid_until.value, market_.stamp.available.value + ttl);
    in.valid_until.value = std::min(in.valid_until.value, cost_runtime_.valid_until.value);
    if (decision_.id) {
        const auto d = decision_ttl().value;
        if (d <= UINT64_MAX - decision_.created.value)
            in.valid_until.value = std::min(in.valid_until.value, decision_.created.value + d);
    } else
        in.valid_until.value = std::min(in.valid_until.value, now_.value);
    in.native_not_before = now_;
    if (config_.native_control.required) {
        in.valid_until.value =
            std::min(in.valid_until.value,
                     native_.status == Status::ok ? native_.valid_until.value : now_.value);
        if (native_granted_) {
            const auto interval = config_.native_control.minimum_interval.value;
            if (interval > UINT64_MAX - native_grant_time_.value)
                in.native_time_overflow = true;
            else
                in.native_not_before.value =
                    std::max(now_.value, native_grant_time_.value + interval);
        }
    } else
        in.native_interval = {};
    if (in.valid_until.value < now_.value)
        in.valid_until = now_;
    std::size_t count{};
    delivery_.for_each([&](std::uint64_t id, const OrderDelivery& d) {
        if (!d.risk_charge.value)
            return;
        if (d.risk_terminal && now_.value >= d.risk_terminal_at.value &&
            now_.value - d.risk_terminal_at.value > in.risk.budget.liquidation_horizon.value)
            return;
        work.captured[count++] = {id,
                                  d.risk_charge,
                                  d.risk_terminal_at,
                                  d.risk_cancel_effective,
                                  d.risk_terminal,
                                  d.risk_cancel_ack};
    });
    in.charges = {work.captured.data(), count};
    return liquidation_schedule::project(in, ledger_, assumptions, work, trace);
}
} // namespace research
