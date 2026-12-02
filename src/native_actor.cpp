#include "research/native_actor.hpp"
#include <algorithm>
namespace research::native_actor {
Actor::Actor(Config c, Observer observer, void* context, AccountObserver account_observer,
             void* account_context)
    : config_(c), source_(source_profile(c)),
      financier_(
          c.financing, source_.account.identity, source_.account.accounting.cash_source,
          {c.epoch.value +
           static_cast<std::uint64_t>(native_scenario::warmup) * native_scenario::cadence + 205},
          {c.epoch.value +
           static_cast<std::uint64_t>(native_scenario::total) * native_scenario::cadence + 205}),
      observer_(observer), context_(context), account_observer_(account_observer),
      account_context_(account_context) {
    core_ = std::make_unique<SessionEngine>(source_.account);
    runtime_ = std::make_unique<RecordedRuntime>(source_);
    emitter_ = std::make_unique<native_scenario::Emitter>(
        native_scenario::PublicId{native_scenario::Family::null, 0, c.epoch});
    venue_ = std::make_unique<native_venue::Venue>();
    collector_ = std::make_unique<native_risk::Collector>(source_, Time{c.epoch.value + 205});
    SourceInput i{};
    i.kind = SourceKind::service;
    i.available = {c.epoch.value - 1000};
    i.service.kind = ServiceKind::boot;
    i.service.id = 1;
    i.service.authority = 12;
    i.service.boot = 1;
    strict(i);
    i.available = {c.epoch.value - 900};
    i.service.kind = ServiceKind::calibration;
    i.service.id = 2;
    i.service.expected_boot = 1;
    i.service.calibration = {77, 1, 1, 1000000, {100}, {0}, {UINT64_MAX}, true};
    strict(i);
    strict(emitter_->snapshot());
    i.available = {c.epoch.value + 204};
    i.service.kind = ServiceKind::resume;
    i.service.id = 3;
    strict(i);
    record(Kind::boot, core_->now());
}
void Actor::refresh() noexcept {
    const auto& a = core_->account();
    view_.events = core_->sequence();
    view_.digest = core_->digest();
    view_.position = a.position;
    view_.pending_buy = a.pending_buy;
    view_.pending_sell = a.pending_sell;
    view_.cash = a.cash;
    view_.fees = a.fees;
    view_.risk_version = core_->risk_publications().newest;
    view_.financing = a.financing;
    view_.debit_interest = a.debit_interest;
    view_.credit_interest = a.credit_interest;
    view_.stock_borrow = a.stock_borrow;
    view_.cash_postings = a.cash_posting_count;
    view_.funding = financier_.state();
}
void Actor::record(Kind kind, Time at, std::uint64_t order, Side side, Quantity q, Price price,
                   Money fee, Time valid_until, CashPosting cash) noexcept {
    refresh();
    if (observer_)
        observer_(context_,
                  {kind, at, last_, order, side, q, price, fee, view_, valid_until, cash});
}
SourceOutcome Actor::append(SourceInput i) {
    i.sequence = ++view_.source_inputs;
    const auto encoded = encode_source_input(i);
    if (!encoded)
        throw std::runtime_error("actor source encode");
    const auto decoded = decode_source_input(encoded.value.view());
    if (!decoded)
        throw std::runtime_error("actor source decode");
    return runtime_->apply(
        decoded.value, [&]() -> const SessionEngine& { return *core_; },
        [&](const Event& e) {
            advance_financing(e.available);
            if (account_observer_)
                account_observer_(account_context_, true, e, *core_, financier_.state());
            auto out = core_->apply(e);
            if (e.kind == EventKind::cash_posting && out.consumed && out.status == Status::ok &&
                financier_.accept(e.cash) != Status::ok)
                throw std::runtime_error("actor financing accept");
            if (account_observer_)
                account_observer_(account_context_, false, e, *core_, financier_.state());
            if (!out.consumed ||
                ((e.kind == EventKind::accepted || e.kind == EventKind::fill ||
                  e.kind == EventKind::order_closure || e.kind == EventKind::cash_posting) &&
                 out.status != Status::ok))
                throw std::runtime_error("actor account fact refused");
            view_.cancel_requests += out.generated_cancels;
            return out;
        });
}
void Actor::strict(SourceInput i) {
    if (append(i).source_status != Status::ok)
        throw std::runtime_error("actor source refused");
}
void Actor::advance_financing(Time at) {
    if (!config_.financing.enabled)
        return;
    const auto* quote = core_->observation();
    if (financier_.advance(at, core_->account(), quote ? quote->ask : Price{}) != Status::ok)
        throw std::runtime_error("actor financing advance");
}
void Actor::finance(Time at, bool final) {
    if (!config_.financing.enabled)
        return;
    const auto post = [&](Time until) {
        if (until.value < core_->now().value)
            throw std::runtime_error("actor financing clock");
        advance_financing(until);
        if (financier_.prepare(until) != Status::ok)
            throw std::runtime_error("actor financing prepare");
        while (const auto next = financier_.next()) {
            SourceInput input{};
            input.kind = SourceKind::clocked_action;
            input.available = until;
            input.clock = {1, 77, 1, until, 0, {}};
            input.action.kind = EventKind::cash_posting;
            input.action.cash = next.value;
            strict(input);
            record(Kind::financing, until, 0, Side::buy, {}, {}, {}, {}, next.value);
        }
    };
    while (financier_.state().next_due.value && financier_.state().next_due.value <= at.value)
        post(financier_.state().next_due);
    if (final && at.value > financier_.state().posted_through.value)
        post(at);
}
void Actor::settle(Time at) {
    finance(at);
    auto result = venue_->settle(at);
    if (!result)
        throw std::runtime_error("actor settlement clock");
    const auto& s = result.value;
    const auto facts = native_venue::facts(s, core_->sequence() + 1);
    if (!facts)
        throw std::runtime_error("actor settlement codec");
    for (std::size_t n = 0; n < facts.value.size; ++n) {
        SourceInput input{};
        input.kind = SourceKind::clocked_action;
        input.available = at;
        input.clock = {1, 77, 1, at, 0, {}};
        input.action = facts.value.events[n];
        strict(input);
    }
    ++view_.settlements;
    if (first_liquidation_order_ && s.order >= first_liquidation_order_)
        ++view_.liquidation_settlements;
    view_.filled += static_cast<std::uint64_t>(s.filled.value);
    record(Kind::settlement, at, s.order, s.side, s.filled, s.quote_price, s.fill.fees);
}
void Actor::intent(Time next_quote) {
    intent_snapshot_.valid = false;
    const bool exiting =
        config_.liquidate && last_.segment == native_scenario::Segment::liquidation;
    if (config_.policy == Policy::cash ||
        (last_.segment != native_scenario::Segment::score && !exiting))
        return;
    const auto out = core_->last_outcome();
    intent_snapshot_ = {};
    auto& snapshot = intent_snapshot_;
    snapshot.valid = true;
    snapshot.tick = last_.tick;
    snapshot.at = core_->now();
    if (const auto* o = core_->observation())
        snapshot.observation = *o;
    if (const auto* f = core_->decision_forecast()) {
        snapshot.forecast = *f;
        snapshot.forecast_known = true;
    }
    snapshot.account = out.account;
    snapshot.policy = out.target_policy;
    snapshot.cost = out.cost_policy;
    snapshot.permission = out.permission;
    snapshot.forecast_status = out.forecast_status;
    snapshot.risk_status = out.risk_status;
    snapshot.native_status = out.native.status;
    snapshot.native_remaining = out.native_remaining;
    snapshot.suggested = out.suggested_delta;
    snapshot.venue_pending = venue_->view().pending;
    snapshot.risk_version = out.risk_version;
    auto quota = out.native_remaining.value;
    auto suggested = out.suggested_delta.value;
    if (venue_->view().pending || !quota || !suggested || (quota > 0) != (suggested > 0) ||
        out.native.status != Status::ok || !out.decision.id ||
        (!out.permission.may_increase && !out.permission.may_reduce)) {
        ++view_.declined;
        return;
    }
    const auto now = advance(core_->now(), {16});
    if (!now || now.value.value > UINT64_MAX - 3 || now.value.value + 3 >= next_quote.value ||
        now.value.value + 3 >= out.native.valid_until.value) {
        ++view_.declined;
        return;
    }
    if (exiting) {
        const auto last =
            closeout_handoff_deadline(source_.account.closeout, source_.account.order_latency);
        if (!last || now.value.value + 3 > last.value.value) {
            ++view_.declined;
            return;
        }
        const auto position = core_->account().position.value;
        if (!position || (quota > 0) == (position > 0) ||
            std::min(std::abs(quota), std::abs(suggested)) > std::abs(position))
            throw std::runtime_error("actor closeout direction");
    }
    if (view_.submits == native_venue::capacity)
        throw std::runtime_error("actor order capacity");
    SourceInput order{};
    order.kind = SourceKind::clocked_action;
    order.available = now.value;
    order.clock = {1, 77, 1, now.value, 0, {}};
    order.action.kind = EventKind::submit;
    const auto id = view_.submits + 1;
    order.action.order = {id,
                          out.decision.id,
                          source_.account.identity,
                          quota > 0 ? Side::buy : Side::sell,
                          {std::min(std::abs(quota), std::abs(suggested))},
                          now.value,
                          0};
    strict(order);
    ++view_.submits;
    intent_snapshot_.submitted = true;
    if (exiting) {
        ++view_.liquidation_submits;
        if (!first_liquidation_order_)
            first_liquidation_order_ = id;
    }
    record(Kind::submit, now.value, id, order.action.order.side, order.action.order.quantity);
    struct Adapter {
        Actor& actor;
        const SourceConfig& config() const {
            return actor.source_;
        }
        const SessionEngine& engine() const {
            return *actor.core_;
        }
        bool forecast_market_ready() const {
            return actor.runtime_->forecast_market_ready();
        }
        const ServiceView& service() const {
            return actor.runtime_->service();
        }
        const OutboxBook& outbox() const {
            return actor.runtime_->outbox();
        }
        SourceOutcome append(SourceInput i) {
            return actor.append(i);
        }
    } adapter{*this};
    BasicOutboxDispatcher<Adapter> dispatcher(adapter);
    auto clock_now = now.value;
    Price sent_limit{};
    Money sent_max_fee{};
    Time sent_valid_until{};
    auto delivery = dispatcher.send(
        DispatchKind::order, id,
        [&]() {
            ++clock_now.value;
            return clock_now;
        },
        [&](DispatchKind) { return core_->transmission_status(id, clock_now); },
        [&](const DispatchCommand& c) {
            sent_limit = c.limit;
            sent_valid_until = c.valid_until;
            sent_max_fee = c.maximum_fee_per_asset;
            const auto status = venue_->receive(c, clock_now);
            return TransportResult{status == Status::ok ? Handoff::handed_off : Handoff::not_sent,
                                   clock_now};
        });
    if (delivery.status != Status::ok || !delivery.called ||
        delivery.outcome != Handoff::handed_off)
        throw std::runtime_error("actor handoff refused");
    record(Kind::handoff, delivery.handoff, id, order.action.order.side,
           order.action.order.quantity, sent_limit, sent_max_fee, sent_valid_until);
}
Status Actor::fail(Status status) noexcept {
    view_.fault = status;
    view_.censored = true;
    refresh();
    return status;
}
Status Actor::step(const native_scenario::Quote& q, bool complete) noexcept {
    if (busy_)
        return Status::wrong_state;
    if (view_.finished)
        return Status::wrong_state;
    if (view_.fault != Status::ok)
        return view_.fault;
    if (view_.quotes && q.tick == last_.tick) {
        return q == last_ && complete ? Status::duplicate : fail(Status::conflict);
    }
    if (!native_scenario::valid(q))
        return fail(Status::invalid);
    if (q.tick != view_.quotes ||
        q.event.value != config_.epoch.value + view_.quotes * native_scenario::cadence)
        return fail(Status::gap);
    busy_ = true;
    try {
        const Time next_quote{q.available.value + native_scenario::cadence};
        while (venue_->next_due() && venue_->next_due().value.value < q.available.value)
            settle(venue_->next_due().value);
        finance(q.available);
        auto market = emitter_->append(q);
        market.sequence = view_.source_inputs + 1;
        strict(market);
        last_ = q;
        if (venue_->publish(q) != Status::ok)
            throw std::runtime_error("actor venue market");
        ++view_.quotes;
        record(Kind::market, q.available);
        if (config_.liquidate && q.segment == native_scenario::Segment::liquidation &&
            !view_.closeout_started) {
            view_.closeout_started = true;
            view_.closeout_entry = core_->account().position;
            record(Kind::closeout, q.available);
        }
        // All arrivals in this known quote interval precede the new intent.
        // No future BBO is inspected, and the source clock never moves back.
        while (venue_->next_due() && venue_->next_due().value.value < next_quote.value)
            settle(venue_->next_due().value);
        intent(next_quote);
        const auto* observation = core_->observation();
        if (!observation)
            throw std::runtime_error("actor missing quote");
        auto plan = collector_->prepare(market, *observation, core_->observation_event_sequence(),
                                        complete);
        const auto sample_time = advance(core_->now(), {16});
        if (!sample_time || sample_time.value.value >= next_quote.value)
            throw std::runtime_error("actor sample clock budget");
        plan.input.available = sample_time.value;
        plan.input.clock.received = sample_time.value;
        (void)append(plan.input);
        const auto risk = runtime_->risk_producer_state(*core_);
        if (risk.estimate.status != Status::ok)
            ++view_.model_unavailable;
        record(Kind::risk, sample_time.value);
        if (plan.status != Status::ok || !plan.emit || risk.last_step.ingest != Status::ok ||
            (risk.estimate.status == Status::ok && !risk.last_step.accepted)) {
            busy_ = false;
            return fail(plan.status != Status::ok ? plan.status : Status::invalid);
        }
        refresh();
        busy_ = false;
        return Status::ok;
    } catch (...) {
        busy_ = false;
        return fail(Status::invalid);
    }
}
View Actor::finish_terminal() noexcept {
    if (busy_ || view_.finished || view_.fault != Status::ok ||
        view_.quotes != native_scenario::total)
        return finish();
    busy_ = true;
    try {
        const Time end{
            config_.epoch.value +
            static_cast<std::uint64_t>(native_scenario::total) * native_scenario::cadence + 205};
        if (core_->now().value > end.value)
            throw std::runtime_error("actor terminal clock");
        finance(end);
        SourceInput input{};
        input.kind = SourceKind::clocked_action;
        input.available = end;
        input.clock = {1, 77, 1, end, 0, {}};
        input.action.kind = EventKind::timer;
        strict(input);
    } catch (...) {
        (void)fail(Status::invalid);
    }
    busy_ = false;
    return finish();
}
View Actor::finish() noexcept {
    if (busy_)
        return view_;
    if (!view_.finished) {
        busy_ = true;
        if (view_.fault == Status::ok) {
            try {
                finance(core_->now(), true);
            } catch (...) {
                (void)fail(Status::invalid);
            }
        }
        view_.finished = true;
        refresh();
        view_.censored = view_.fault != Status::ok || view_.quotes != native_scenario::total ||
                         venue_->view().pending || view_.position.value ||
                         view_.pending_buy.value || view_.pending_sell.value;
        record(Kind::finish, core_->now());
        busy_ = false;
    }
    return view_;
}
} // namespace research::native_actor
