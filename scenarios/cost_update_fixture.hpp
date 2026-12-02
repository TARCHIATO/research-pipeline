#pragma once
#include "research/journal.hpp"
#include <memory>
#include <stdexcept>
namespace research::qualification {
inline PipelineConfig updating_cost_config(bool parent = false) {
    PipelineConfig c{};
    c.initial_cash = {100000 * money_scale};
    c.fee_per_asset = {10};
    c.tracking.max_child = {4};
    c.forecast.imbalance_coefficient = .4;
    c.forecast.ambiguity = 0;
    c.capital.enabled = true;
    c.capital.max_short = {50};
    c.accounting = {7, 8, 9};
    c.tracking.mode = parent ? Mode::parent_execution : Mode::directional;
    c.parent.source = 8;
    c.cost_runtime = {true,
                      901,
                      1,
                      {0},
                      {3000},
                      parent ? Duration{} : c.forecast.horizon,
                      {.001, .002, .003, .004, .0005, .0001, {10}}};
    c.cost_updates = true;
    return c;
}
inline CostUpdate replacement(const PipelineConfig& c, std::uint64_t expected, Time available,
                              Time until) {
    CostUpdate u{};
    u.source = c.cost_runtime.source;
    u.expected_version = expected;
    u.version = expected + 1;
    u.identity = c.identity;
    u.observed_through = {available.value - 1};
    u.available = available;
    u.valid_until = until;
    u.horizon = c.cost_runtime.horizon;
    u.provenance.fill(7);
    u.provenance[0] = static_cast<std::uint8_t>(u.version & 255U);
    u.model = c.cost_runtime.model;
    return u;
}
struct CostUpdateDriver {
    PipelineConfig config;
    std::unique_ptr<SessionEngine> memory;
    std::unique_ptr<DurableSession> journal;
    std::uint64_t seq{}, clock{999}, quotes{};
    Observation quote{};
    Event last{};
    explicit CostUpdateDriver(PipelineConfig c, const std::filesystem::path& path = {})
        : config(c) {
        if (path.empty())
            memory = std::make_unique<SessionEngine>(c);
        else
            journal = DurableSession::create(path, c);
        if (!core().valid_config())
            throw std::runtime_error("cost update config");
    }
    const SessionEngine& core() {
        return journal ? journal->engine() : *memory;
    }
    EventOutcome emit(Event e, Status expected = Status::ok) {
        e.sequence = ++seq;
        e.available = {++clock};
        last = e;
        EventOutcome out{};
        if (journal) {
            const auto a = journal->append(e);
            if (!a.committed)
                throw std::runtime_error("commit");
            out = a.outcome;
        } else
            out = memory->apply(e);
        if (!out.consumed || out.status != expected || out.action_status != Status::ok)
            throw std::runtime_error("event " + std::to_string(seq) + " status " +
                                     std::to_string(static_cast<unsigned>(out.status)));
        return out;
    }
    EventOutcome market() {
        Event e{};
        e.kind = EventKind::observation;
        quote = {{{1, 1, 1}, ++quotes, {clock + 1}, {clock + 1}, Quality::valid, true},
                 {100 * money_scale},
                 {100 * money_scale},
                 {100000},
                 {1000}};
        e.observation = quote;
        return emit(e);
    }
    EventOutcome mandate() {
        Event e{};
        if (config.tracking.mode == Mode::parent_execution) {
            e.kind = EventKind::parent_start;
            e.parent = {1, 8, {1, 1, 1}, Side::buy, {6}, {2000000000}, false};
        }
        return emit(e);
    }
    EventOutcome submit(std::uint64_t id, std::int64_t quantity) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {id,
                   core().last_outcome().decision.id,
                   {1, 1, 1},
                   Side::buy,
                   {quantity},
                   {clock + 1},
                   config.tracking.mode == Mode::parent_execution ? 1U : 0U};
        return emit(e);
    }
    EventOutcome response(EventKind kind, std::uint64_t ref, Time exchange = {}) {
        Event e{};
        e.kind = kind;
        e.reference = ref;
        e.exchange = exchange;
        return emit(e);
    }
    EventOutcome fill(std::uint64_t id, std::uint64_t order, std::int64_t qty, Time exchange) {
        Event e{};
        e.kind = EventKind::fill;
        e.fill = {id,         order,    {1, 1, 1},  {qty}, {100 * money_scale},
                  {qty * 10}, exchange, {clock + 1}};
        return emit(e);
    }
    EventOutcome update(CostUpdate u, Status expected = Status::ok) {
        Event e{};
        e.kind = EventKind::cost_update;
        e.cost_update = u;
        return emit(e, expected);
    }
};
template <class Observe> void cost_update_cycle(CostUpdateDriver& d, Observe observe) {
    const auto seen = [&](const EventOutcome& o) { observe(d.last, o, d.quote, d.core()); };
    seen(d.market());
    seen(d.mandate());
    seen(d.submit(1, 4));
    seen(d.response(EventKind::transmitted, 1));
    seen(d.response(EventKind::accepted, 1, {1003}));
    seen(d.fill(1, 1, 1, {1004}));
    auto u = replacement(d.config, 1, {1006}, {1010});
    u.model.buy_entry_extra = 10;
    seen(d.update(u));
    seen(d.response(EventKind::cancel_transmitted, 1));
    seen(d.response(EventKind::cancel_accepted, 1, {1007}));
    seen(d.fill(2, 1, 1, {1007}));
    d.clock = 1010;
    seen(d.response(EventKind::timer, 0));
    auto v = replacement(d.config, 2, {1012}, {1100});
    seen(d.update(v));
    seen(d.market());
    Event e{};
    e.kind = EventKind::order_closure;
    e.closure = {1, 9, 1, {1, 1, 1}, {2}, {1013}, {1014}};
    seen(d.emit(e));
    const auto a = d.core().account();
    e = {};
    e.kind = EventKind::account_reconciliation;
    e.reconciliation = {1,
                        9,
                        {1, 1, 1},
                        a.cash,
                        a.fees,
                        a.financing,
                        a.position,
                        a.fill_count,
                        a.correction_count,
                        a.cash_posting_count,
                        d.core().borrow_revision(),
                        {1014},
                        {1015}};
    seen(d.emit(e));
    seen(d.market());
    seen(d.submit(2, 4));
    seen(d.response(EventKind::transmitted, 2));
    seen(d.response(EventKind::accepted, 2, {1018}));
    seen(d.fill(3, 2, 4, {1019}));
    seen(d.update(u, Status::duplicate));
    auto bad = replacement(d.config, 2, {1022}, {1100});
    bad.version = 4;
    seen(d.update(bad, Status::conflict));
    bad = replacement(d.config, 3, {1023}, {1100});
    bad.observed_through = {1030};
    seen(d.update(bad, Status::future));
    d.clock = 1100;
    seen(d.response(EventKind::timer, 0));
}
} // namespace research::qualification
