#pragma once
#include "risk_runtime_fixture.hpp"
namespace research::qualification {
inline PipelineConfig paced_config() {
    auto c = risk_config();
    c.risk_control.pacing = {true, {1}};
    return c;
}
template <class Record> void liquidation_cycle(RiskDriver& d, Record&& record) {
    const auto emit = [&](const EventOutcome& o) { record(d.last, o, d.core()); };
    emit(d.market(Status::unavailable));
    emit(d.update());
    Event e{};
    e.kind = EventKind::submit;
    e.order = {
        1, d.core().last_outcome().decision.id, d.config.identity, Side::buy, {2}, {d.time + 1}, 0};
    emit(d.emit(e, Status::infeasible));
    emit(d.submit(1, 1));
    auto first = d.last;
    const auto sent = d.time;
    emit(d.fact(EventKind::transmitted, 1));
    emit(d.fact(EventKind::accepted, 1, {d.time + 1}));
    e = {};
    e.kind = EventKind::fill;
    e.fill = {1, 1, d.config.identity, {1}, d.quote.ask, {100}, {sent}, {d.time + 1}};
    emit(d.emit(e));
    const auto unit = d.core().last_outcome().risk_pacing.next_unit.value;
    if (!unit || unit <= d.time + 1)
        throw std::runtime_error("pace wakeup");
    d.time = unit - 2;
    emit(d.fact(EventKind::timer, 0));
    emit(d.fact(EventKind::timer, 0));
    emit(d.submit(2, 1));
    auto second = d.last;
    emit(d.fact(EventKind::rejected, 2, {d.time + 1}));
    emit(d.emit(second, Status::duplicate));
    emit(d.update());
    e = {};
    e.kind = EventKind::risk_update;
    e.risk_update = risk_publication(d.config, d.quote, 2, {d.time + 2});
    emit(d.emit(e, Status::future));
    emit(d.fact(EventKind::timer, 0));
    emit(d.update());
    d.time += 50000;
    emit(d.fact(EventKind::timer, 0));
    emit(d.update({0}));
    emit(d.update());
    d.time += 50000;
    emit(d.fact(EventKind::timer, 0));
    e = {};
    e.kind = EventKind::observation;
    d.quote.stamp.sequence = ++d.quotes;
    d.quote.stamp.exchange = d.quote.stamp.available = {d.time + 1};
    d.quote.bid_size = {1000};
    d.quote.ask_size = {3000};
    e.observation = d.quote;
    emit(d.emit(e));
    emit(d.submit(3, -1));
    const auto sell = d.time;
    auto o = d.fact(EventKind::cancel_request, 3);
    emit(o);
    emit(d.fact(EventKind::cancel_accepted, o.cancel_id, {d.time + 1}));
    e = {};
    e.kind = EventKind::fill;
    e.fill = {2, 3, d.config.identity, {1}, d.quote.bid, {100}, {sell}, {d.time + 1}};
    emit(d.emit(e));
    e = {};
    e.kind = EventKind::cash_posting;
    e.cash = {1, 8, 0, d.config.identity, CashKind::debit_interest, {50}, {1}, {2}, {d.time + 1}};
    emit(d.emit(e));
    d.time = d.core().last_outcome().risk_valid_until.value;
    emit(d.fact(EventKind::timer, 0));
    emit(d.market(Status::stale));
    emit(d.update());
    (void)first;
}
} // namespace research::qualification
