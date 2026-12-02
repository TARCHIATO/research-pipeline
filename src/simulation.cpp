#include "research/simulation.hpp"
#include <algorithm>
#include <limits>
namespace research {
std::uint64_t SyntheticMarket::random() noexcept {
    // Fully specified integer generator; not a model of real order flow.
    rng_ ^= rng_ >> 12;
    rng_ ^= rng_ << 25;
    rng_ ^= rng_ >> 27;
    return rng_ * UINT64_C(2685821657736338717);
}
Result<Observation> SyntheticMarket::next() noexcept {
    if (config_.cadence.value == 0 || sequence_ == std::numeric_limits<std::uint64_t>::max())
        return {};
    const auto next_sequence = sequence_ + 1;
    if (next_sequence > std::numeric_limits<std::uint64_t>::max() / config_.cadence.value)
        return {{}, Status::overflow};
    std::int64_t move = (random() & 1U) ? 10'000 : -10'000;
    if (config_.scenario == Scenario::trend)
        move += 2'000;
    if (config_.scenario == Scenario::reversal)
        move += next_sequence < 500 ? 3'000 : -3'000;
    if (config_.scenario == Scenario::gap && next_sequence % 257 == 0)
        move -= 500'000;
    std::int64_t mid{};
    if (!checked_add(mid_, move, mid) || mid <= 10'000 ||
        mid > std::numeric_limits<std::int64_t>::max() - 10'000)
        return {{}, Status::invalid};
    mid_ = mid;
    sequence_ = next_sequence;
    const Time now{sequence_ * config_.cadence.value};
    const auto bid_size = static_cast<std::int64_t>(100 + random() % 901);
    const auto ask_size = static_cast<std::int64_t>(100 + random() % 901);
    return {{{{1, 1, 1}, sequence_, now, now, Quality::valid, sequence_ == 1},
             {mid_ - 5'000},
             {mid_ + 5'000},
             {bid_size},
             {ask_size}},
            Status::ok};
}
Pipeline::Pipeline(PipelineConfig c) noexcept
    : config_(c), ledger_(c.identity, c.initial_cash), supervisor_(c.supervision),
      drawdown_{c.initial_cash, c.drawdown_limit, false} {
    if (c.identity.session == 0 || c.identity.generation == 0 || c.identity.instrument == 0 ||
        c.initial_cash.value <= 0 || c.fee_per_asset.value < 0 || c.order_latency.value == 0 ||
        c.drawdown_limit.value <= 0 || c.tracking.mode != Mode::directional)
        terminal_fault_ = Status::invalid;
    if (!valid_cost_runtime(c.cost_runtime, c.tracking.mode, c.forecast.horizon, c.fee_per_asset))
        terminal_fault_ = Status::invalid;
    if (c.risk_control.enabled || c.risk_control.pacing.enabled ||
        c.risk_control.pacing.burst.value != 0 || c.published_forecast.enabled ||
        c.fallback.reducing_hold.value != 0 || c.cost_updates || c.closeout != CloseoutConfig{} ||
        !default_decision_policy(c.decision_policy))
        terminal_fault_ = Status::unsupported;
}
void Pipeline::hash(std::uint64_t x) noexcept {
    // Canonical little-endian integer fields, never padding or object addresses.
    for (unsigned i = 0; i < 8; ++i) {
        digest_ ^= (x >> (i * 8)) & UINT64_C(255);
        digest_ *= UINT64_C(1099511628211);
    }
}
void Pipeline::hash_step(const Step& s) noexcept {
    hash(s.observation.stamp.identity.session);
    hash(s.observation.stamp.identity.generation);
    hash(s.observation.stamp.identity.instrument);
    hash(s.observation.stamp.sequence);
    hash(s.observation.stamp.available.value);
    hash(s.observation.stamp.exchange.value);
    hash(static_cast<std::uint64_t>(s.observation.stamp.quality));
    hash(s.observation.stamp.full_snapshot ? 1 : 0);
    hash(static_cast<std::uint64_t>(s.observation.bid.value));
    hash(static_cast<std::uint64_t>(s.observation.ask.value));
    hash(static_cast<std::uint64_t>(s.observation.bid_size.value));
    hash(static_cast<std::uint64_t>(s.observation.ask_size.value));
    hash(s.decision.id);
    hash(static_cast<std::uint64_t>(s.decision.target.value));
    hash(static_cast<std::uint64_t>(s.decision.status));
    hash(s.submitted.id);
    hash(static_cast<std::uint64_t>(s.submitted.side));
    hash(static_cast<std::uint64_t>(s.submitted.quantity.value));
    hash(s.fill.id);
    hash(s.fill.order_id);
    hash(static_cast<std::uint64_t>(s.fill.quantity.value));
    hash(static_cast<std::uint64_t>(s.fill.price.value));
    hash(static_cast<std::uint64_t>(s.fill.fees.value));
    hash(s.canceled_order_id);
    hash(static_cast<std::uint64_t>(s.account.cash.value));
    hash(static_cast<std::uint64_t>(s.account.position.value));
    hash(static_cast<std::uint64_t>(s.account.fees.value));
    hash(static_cast<std::uint64_t>(s.account.pending_buy.value));
    hash(static_cast<std::uint64_t>(s.account.pending_sell.value));
    hash(s.account.fill_count);
    hash(static_cast<std::uint64_t>(s.equity.value));
    hash(std::bit_cast<std::uint64_t>(s.cost_per_asset));
    hash(static_cast<std::uint64_t>(s.status));
    hash(static_cast<std::uint64_t>(s.permission.state));
    hash(static_cast<std::uint64_t>(s.permission.reason));
}
Step Pipeline::on_observation(const Observation& o) noexcept {
    Step out{};
    out.observation = o;
    const auto finish = [&]() noexcept {
        out.account = ledger_.account();
        hash_step(out);
        out.digest = digest_;
        return out;
    };
    if (terminal_fault_ != Status::ok) {
        out.status = terminal_fault_;
        return finish();
    }
    if (o.stamp.available.value < now_.value || o.stamp.identity != config_.identity) {
        supervisor_.invalidate(Status::incompatible);
        out.permission = supervisor_.check(now_);
        out.status = Status::incompatible;
        return finish();
    }
    now_ = o.stamp.available;
    const auto validity = supervisor_.observe(o, now_);
    out.permission = supervisor_.check(now_);
    if (validity != Status::ok) {
        out.status = validity;
        return finish();
    }
    // This causal baseline fills an aggressive child at the FIRST admissible
    // observed quote after its latency. No intrabar path or hidden queue.
    if (pending_.id != 0 && now_.value >= fill_due_.value) {
        const auto available = pending_.side == Side::buy ? o.ask_size.value : o.bid_size.value;
        const auto executed = std::min(pending_.quantity.value, available);
        std::int64_t fee{};
        if (!checked_mul(executed, config_.fee_per_asset.value, fee)) {
            out.status = terminal_fault_ = Status::overflow;
            return finish();
        }
        if (executed > 0) {
            const Fill fill{++fill_id_,
                            pending_.id,
                            pending_.identity,
                            {executed},
                            pending_.side == Side::buy ? o.ask : o.bid,
                            {fee},
                            now_,
                            now_};
            const auto applied = ledger_.apply(fill);
            if (applied != Status::ok) {
                out.status = terminal_fault_ = applied;
                return finish();
            }
            out.fill = fill;
        }
        if (executed < pending_.quantity.value) {
            auto canceled = ledger_.request_cancel(pending_.id);
            if (canceled == Status::ok)
                canceled = ledger_.cancel_ack(pending_.id, now_);
            if (canceled != Status::ok) {
                out.status = terminal_fault_ = canceled;
                return finish();
            }
            out.canceled_order_id = pending_.id;
        }
        pending_ = {}; // explicit IOC baseline: unfilled residual is canceled
    }
    const auto equity = ledger_.liquidation_value(o.bid, o.ask);
    if (!equity) {
        out.status = terminal_fault_ = equity.status;
        return finish();
    }
    out.equity = equity.value;
    const auto dd = drawdown_.update(equity.value);
    if (dd != Status::ok) {
        out.status = terminal_fault_ = dd;
        return finish();
    }
    if (drawdown_.breached) {
        out.permission.state = OperationalState::reduce_only;
        out.permission.may_increase = false;
    }
    const auto forecast = forecast_imbalance(o, now_, config_.forecast);
    if (!forecast) {
        out.status = forecast.status;
        return finish();
    }
    const auto forecast_status = validate_forecast(forecast.value, o, now_);
    if (forecast_status != Status::ok) {
        out.status = forecast_status;
        return finish();
    }
    const auto bound = position_limit(o, config_.risk);
    if (!bound) {
        out.status = terminal_fault_ = bound.status;
        return finish();
    }
    if (config_.cost_runtime.enabled) {
        const auto status = cost_runtime_status(config_.cost_runtime, now_);
        if (status != Status::ok) {
            out.status = status;
            out.permission = {OperationalState::suspended, status, false, false};
            return finish();
        }
        auto effective = forecast.value;
        effective.valid_until.value =
            std::min(effective.valid_until.value, config_.cost_runtime.valid_until.value);
        out.cost_policy = cost_decision(ledger_.account(), effective, o, now_,
                                        {OperationalState::normal, Status::ok, true, true},
                                        {config_.target, config_.risk, config_.tracking,
                                         config_.quantity_step, config_.cost_runtime.model});
        out.target_policy = out.cost_policy.policy;
        if (out.cost_policy.status != Status::ok) {
            out.status = out.cost_policy.status;
            return finish();
        }
    } else
        out.target_policy = publish_target(
            ledger_.account().position, forecast.value, o, now_,
            {config_.target, config_.risk, config_.quantity_step, config_.fee_per_asset});
    out.cost_per_asset = out.target_policy.cost_per_asset;
    if (out.target_policy.status != Status::ok) {
        out.status = terminal_fault_ = out.target_policy.status;
        return finish();
    }
    if (drawdown_.breached) {
        out.target_policy.target = {0};
        out.target_policy.reason = TargetReason::drawdown_override;
        out.target_policy.active_constraints |=
            static_cast<std::uint32_t>(TargetConstraint::drawdown);
    }
    out.decision = {++decision_id_, o.stamp, now_, out.target_policy.target, Status::ok};
    out.target_policy.decision_id = out.decision.id;
    if (config_.cost_runtime.enabled)
        out.cost_policy.policy.decision_id = out.decision.id;
    Result<Quantity> delta{};
    if (config_.cost_runtime.enabled) {
        const auto action =
            commitment_action(out.decision.target, ledger_.account(), bound.value, out.permission,
                              config_.tracking, config_.quantity_step);
        delta = {action.delta, action.status};
    } else
        delta = tracking_delta(out.decision.target, ledger_.account(), bound.value, out.permission,
                               config_.tracking, config_.quantity_step);
    if (!delta) {
        out.status = delta.status;
        return finish();
    }
    if (pending_.id != 0 || delta.value.value == 0)
        return finish();
    const auto due = advance(now_, config_.order_latency);
    if (!due) {
        out.status = terminal_fault_ = due.status;
        return finish();
    }
    OrderRequest request{++order_id_,
                         out.decision.id,
                         config_.identity,
                         delta.value.value > 0 ? Side::buy : Side::sell,
                         {std::abs(delta.value.value)},
                         now_};
    auto submitted = ledger_.submit(request);
    if (submitted == Status::ok)
        submitted = ledger_.accept(request.id);
    if (submitted != Status::ok) {
        out.status = terminal_fault_ = submitted;
        return finish();
    }
    pending_ = request;
    fill_due_ = due.value;
    out.submitted = request;
    return finish();
}
} // namespace research
