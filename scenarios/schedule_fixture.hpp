#pragma once
#include "liquidation_fixture.hpp"
namespace research::qualification {
inline PipelineConfig schedule_config(bool pacing = true) {
    auto c = paced_config();
    if (!pacing)
        c.risk_control.pacing = {};
    c.order_latency = {2};
    c.risk_control.budget.liquidation_horizon = {10};
    c.risk_control.budget.input_ttl = c.forecast.ttl = {1000000000000};
    return c;
}
inline EventOutcome at(RiskDriver& d, Event e, Time t, Status s = Status::ok) {
    if (!t.value || t.value <= d.time)
        throw std::runtime_error("schedule clock");
    d.time = t.value - 1;
    return d.emit(e, s);
}
inline void schedule_fill(RiskDriver& d, std::uint64_t fill_id, std::uint64_t order_id, Quantity q,
                          Side side, Time t) {
    Event e{};
    e.kind = EventKind::fill;
    e.fill = {fill_id,
              order_id,
              d.config.identity,
              q,
              side == Side::buy ? d.quote.ask : d.quote.bid,
              {q.value * d.config.fee_per_asset.value},
              t,
              t};
    (void)at(d, e, t);
}
inline void seed_schedule(RiskDriver& d, bool live = false) {
    d.market(Status::unavailable);
    d.update();
    d.submit(1, 1);
    if (live)
        return;
    schedule_fill(d, 1, 1, {1}, Side::buy, {d.time + d.config.order_latency.value});
    d.submit(2, 1);
    schedule_fill(d, 2, 2, {1}, Side::buy, {d.time + d.config.order_latency.value});
    Event e{};
    e.kind = EventKind::observation;
    d.quote.stamp.sequence = ++d.quotes;
    d.quote.stamp.exchange = d.quote.stamp.available = {d.time + 1};
    d.quote.bid_size = d.quote.ask_size = {1000};
    e.observation = d.quote;
    (void)d.emit(e);
    d.update({10}); // capacity1; both old charges still held
}
struct ScheduleFixture final {
    Ledger<> ledger{{1, 1, 1}, {2000000000}};
    liquidation_schedule::Input input{};
    std::array<liquidation_schedule::Charge, 4> charges{};
    explicit ScheduleFixture(std::int64_t q = 2, std::int64_t capacity = 1,
                             std::uint64_t horizon = 10, bool paced = true) {
        auto c = schedule_config(paced);
        c.risk_control.budget.liquidation_horizon = {horizon};
        input.status = Status::ok;
        input.now = {100};
        input.valid_until = {1000000};
        input.order_latency = {2};
        input.native_not_before = input.now;
        input.closure_source = 9;
        input.broker = c.capital;
        input.risk = {c.risk_control.budget,
                      {c.target, c.risk, c.tracking, {1}, c.cost_runtime.model, c.decision_policy},
                      9};
        input.observation = {{{1, 1, 1}, 1, {1}, {1}, Quality::valid, true},
                             {99999990},
                             {100000010},
                             {1000},
                             {1000}};
        input.inputs = risk_publication(c, input.observation, 0, {1}, {capacity * 10}).inputs;
        input.inputs.valid_until = {UINT64_MAX};
        input.inputs.sigma_h = {1000000};
        input.pacing = paced;
        input.pacer = risk_liquidation::Pacer(c.risk_control.pacing, {horizon});
        if (paced && input.pacer.publish({capacity}, {UINT64_MAX}, {100}) != Status::ok)
            throw std::runtime_error("fixture pace");
        if (q) {
            const auto side = q > 0 ? Side::buy : Side::sell;
            const Quantity n{q > 0 ? q : -q};
            if (ledger.submit({1, 1, c.identity, side, n, {1}, 0},
                              side == Side::buy ? input.observation.ask : input.observation.bid,
                              {100}) != Status::ok ||
                ledger.apply({1,
                              1,
                              c.identity,
                              n,
                              side == Side::buy ? input.observation.ask : input.observation.bid,
                              {n.value * 100},
                              {1},
                              {1}}) != Status::ok)
                throw std::runtime_error("fixture seed");
            if (ledger.close({1, 9, 1, c.identity, n, {99}, {99}}, 9) != Status::ok)
                throw std::runtime_error("fixture closure");
            charges[0] = {1, n, {99}, {}, true, false};
            input.charges = {charges.data(), 1};
        }
    }
};
} // namespace research::qualification
