#include "research/economic.hpp"
#include "research/sha256.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace research::economic {
PipelineConfig configuration(const learning::Model& m, Config e) {
    if (!learning::valid_model(m) || e.latency != m.config.labels.latency ||
        e.horizon != m.config.labels.horizon || e.fee_per_asset.value < 0 ||
        e.fee_per_asset.value > 1000000 || e.points < 32 || e.points > 4096 ||
        e.latency.value == 0 || e.latency.value > 500000 || e.latency.value % 100000 != 0 ||
        e.policy > Policy::zero_reference || m.config.minimum_bucket != 1000000)
        throw std::invalid_argument("economic configuration/model contract");
    PipelineConfig c{};
    c.cost_runtime = e.cost_runtime;
    c.initial_cash = {1000 * money_scale};
    c.forecast.horizon = e.horizon;
    c.forecast.ttl = {1000000};
    c.forecast.ambiguity = 0;
    c.forecast.variance = m.global.variance; // shared risk proxy, including zero control
    c.target = {0, 200, {8}};
    c.risk = {{8}, {800 * money_scale}, .1};
    c.tracking.max_child = {4};
    c.order_latency = e.latency;
    c.fee_per_asset = e.fee_per_asset;
    c.drawdown_limit = {5 * money_scale};
    c.capital.enabled = true;
    c.capital.max_short = {8};
    c.capital.price_stress_ppm = 10000;
    c.published_forecast = {true,
                            e.policy == Policy::zero_reference,
                            81,
                            m.config.version,
                            e.policy == Policy::zero_reference ? 1000001ULL : 128ULL,
                            provenance::sha256(learning::encode_model(m)),
                            m.config.available,
                            e.latency,
                            m.config.tick};
    return c;
}
Runner::Runner(std::string_view artifact, Config c)
    : config_(c), pipeline_(configuration(learning::decode_model(artifact).value, c)),
      publisher_(artifact, pipeline_),
      features_({pipeline_.published_forecast.tick, pipeline_.forecast.ttl}),
      core_(std::make_unique<SessionEngine>(pipeline_)), peak_(pipeline_.initial_cash) {
    if (!publisher_.ready() || !core_->valid_config())
        throw std::invalid_argument("economic publisher/session");
}
EventOutcome Runner::emit(Event e) {
    e.sequence = ++sequence_;
    const auto out = core_->apply(e);
    if (!out.consumed || out.status != Status::ok || out.action_status != Status::ok ||
        out.reconciliation_required)
        throw std::runtime_error("economic event rejected: kind " +
                                 std::to_string(static_cast<unsigned>(e.kind)) + " status " +
                                 std::to_string(static_cast<unsigned>(out.status)));
    return out;
}
void Runner::send_cancels(Time now) {
    // The run admits only one live order; callbacks do not recursively mutate
    // the fixed table while enumerating it.
    std::uint64_t id{};
    core_->for_each_pending_cancel([&](const CancelAttempt& c) noexcept {
        if (!c.transmitted)
            id = c.id;
    });
    if (!id)
        return;
    if (pending_cancel_)
        throw std::runtime_error("more than one cancel");
    Event e{};
    e.kind = EventKind::cancel_transmitted;
    e.reference = id;
    e.available = now;
    (void)emit(e);
    pending_cancel_ = id;
    const auto due = advance(now, config_.latency);
    if (!due)
        throw std::runtime_error("cancel time overflow");
    cancel_due_ = due.value;
}
void Runner::settle(const Observation& q) {
    const auto now = q.stamp.available;
    const auto match = [&] {
        const auto* order = core_->order(pending_order_);
        if (!order || !core_->delivery(pending_order_)->transmitted)
            throw std::runtime_error("untransmitted match");
        Event e{};
        e.available = now;
        e.exchange = now;
        e.kind = EventKind::accepted;
        e.reference = pending_order_;
        (void)emit(e);
        const bool buy = order->request.side == Side::buy;
        const auto quantity = order->request.quantity.value;
        e = {};
        e.available = now;
        e.kind = EventKind::fill;
        e.fill = {++fill_id_,
                  pending_order_,
                  pipeline_.identity,
                  {quantity},
                  buy ? q.ask : q.bid,
                  {quantity * config_.fee_per_asset.value},
                  now,
                  now};
        (void)emit(e);
        turnover_ += static_cast<std::uint64_t>(quantity);
        const auto half = (q.ask.value - q.bid.value) / 2;
        spread_cost_.value += quantity * half;
        const auto mid = (q.ask.value + q.bid.value) / 2;
        mid_cash_.value += (buy ? -1 : 1) * quantity * mid;
        pending_order_ = 0;
    };
    const auto cancel = [&] {
        Event e{};
        e.available = now;
        e.exchange = now;
        e.reference = pending_cancel_;
        // All original commands precede their cancellation and use equal
        // latency. A cancel reaching a fully filled IOC is rejected.
        const auto* c = core_->cancel(pending_cancel_);
        const auto* order = core_->order(c->order_id);
        e.kind = order->state == OrderState::filled ? EventKind::cancel_rejected
                                                    : EventKind::cancel_accepted;
        (void)emit(e);
        ++cancel_replies_;
        if (e.kind == EventKind::cancel_accepted)
            pending_order_ = 0;
        pending_cancel_ = 0;
    };
    if (pending_order_ && match_due_.value <= now.value &&
        (!pending_cancel_ || match_due_.value <= cancel_due_.value))
        match();
    if (pending_cancel_ && cancel_due_.value <= now.value)
        cancel();
    if (pending_order_ && match_due_.value <= now.value)
        match();
}
Row Runner::step(Observation q) {
    if (!data::valid_quote(q) || q.stamp.available.value > UINT64_MAX - 1000010 ||
        q.stamp.exchange.value > q.stamp.available.value || q.bid.value > 1000000000 ||
        q.ask.value > 1000000000 || q.bid.value % pipeline_.published_forecast.tick.value != 0 ||
        q.ask.value % pipeline_.published_forecast.tick.value != 0 || q.bid_size.value < 4 ||
        q.ask_size.value < 4 ||
        (previous_.value != 0 && q.stamp.available.value - previous_.value != 100000) ||
        observations_ >= config_.points || q.stamp.available.value < previous_.value ||
        q.stamp.sequence != observations_ + 1 || q.stamp.full_snapshot != (observations_ == 0) ||
        q.ask.value < q.bid.value || (q.ask.value - q.bid.value) % 2 != 0)
        throw std::invalid_argument("economic stream order/grid");
    q.stamp.identity = pipeline_.identity;
    if (previous_.value != 0) {
        const auto position = core_->account().position.value;
        exposure_ += static_cast<std::uint64_t>(position < 0 ? -position : position) *
                     (q.stamp.available.value - previous_.value);
    }
    settle(q); // received venue outcomes precede this quote's new decisions
    Event e{};
    e.available = q.stamp.available;
    e.kind = EventKind::observation;
    e.observation = q;
    const auto market_event = emit(e).sequence;
    send_cancels(e.available);
    const auto features = features_.observe(q, q.stamp.available);
    if (!features)
        throw std::runtime_error("economic features");
    e = {};
    e.kind = EventKind::forecast;
    e.available = {q.stamp.available.value + 10};
    e.forecast = publisher_.publish(features.value, e.available, market_event);
    const auto out = emit(e);
    const auto tail = config_.latency.value / 100000 + 3;
    if (observations_ + tail < config_.points && !pending_order_ && !pending_cancel_ &&
        out.suggested_delta.value != 0) {
        const auto delta = out.suggested_delta.value;
        e = {};
        e.available = core_->now();
        e.kind = EventKind::submit;
        e.order = {++order_id_,
                   out.decision.id,
                   pipeline_.identity,
                   delta > 0 ? Side::buy : Side::sell,
                   {delta > 0 ? delta : -delta},
                   e.available};
        (void)emit(e);
        if (core_->transmission_status(order_id_, e.available) != Status::ok)
            throw std::runtime_error("economic transmission not admissible");
        pending_order_ = order_id_;
        match_due_ = advance(e.available, config_.latency).value;
        e = {};
        e.available = core_->now();
        e.kind = EventKind::transmitted;
        e.reference = order_id_;
        (void)emit(e);
    }
    ++observations_;
    previous_ = q.stamp.available;
    const auto& a = core_->account();
    const auto pos = a.position.value;
    const auto closing = (pos < 0 ? -pos : pos) * config_.fee_per_asset.value;
    const auto equity = a.cash.value + pos * (pos >= 0 ? q.bid.value : q.ask.value) - closing;
    peak_.value = std::max(peak_.value, equity);
    drawdown_.value = std::max(drawdown_.value, peak_.value - equity);
    if (core_->capital().status != Status::ok || core_->capital().breached || std::abs(pos) > 8 ||
        a.pending_buy.value > 4 || a.pending_sell.value > 4)
        throw std::runtime_error("economic risk invariant");
    return {observations_ - 1,   sequence_, core_->digest(), order_id_, fill_id_,
            cancel_replies_,     q,         out.forecast,    a,         out.decision.target,
            out.suggested_delta, {equity},  {closing},       drawdown_, exposure_};
}
Summary Runner::summary(const Row& row) const {
    if (observations_ != config_.points || pending_order_ || pending_cancel_ ||
        core_->account().pending_buy.value != 0 || core_->account().pending_sell.value != 0 ||
        core_->last_outcome().unresolved_cancels != 0 ||
        core_->last_outcome().unconfirmed_orders != 0)
        throw std::runtime_error("economic terminal drain");
    const auto& a = core_->account();
    const auto mid = (row.quote.ask.value + row.quote.bid.value) / 2;
    const auto gross = mid_cash_.value + a.position.value * mid;
    const auto exit_half =
        std::abs(a.position.value) * (row.quote.ask.value - row.quote.bid.value) / 2;
    const auto pnl = row.equity.value - pipeline_.initial_cash.value;
    if (pnl !=
        gross - spread_cost_.value - exit_half - a.fees.value - row.closing_fee_reserve.value)
        throw std::runtime_error("economic PnL decomposition");
    return {observations_,  sequence_,
            order_id_,      fill_id_,
            turnover_,      cancel_replies_,
            exposure_,      rejected_,
            a.cash,         a.fees,
            row.equity,     {pnl},
            drawdown_,      row.closing_fee_reserve,
            {gross},        {spread_cost_.value + exit_half},
            a.position,     a.pending_buy,
            a.pending_sell, core_->digest()};
}
} // namespace research::economic
