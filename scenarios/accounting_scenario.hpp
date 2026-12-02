#pragma once
#include "research/events.hpp"
#include <vector>
namespace research::qualification {
inline Time second(std::uint64_t n) {
    return {n * 1'000'000'000};
}
inline PipelineConfig accounting_config() {
    PipelineConfig c{};
    c.initial_cash = {1000 * money_scale};
    c.accounting = {7, 8, 9};
    c.capital = {true, {5}, {300 * money_scale}, 500'000, 250'000, 0, 10};
    c.tracking.max_child = {20};
    c.risk.max_top_participation = .5;
    c.forecast.imbalance_coefficient = .1;
    c.forecast.ttl = {600'000'000'000};
    c.supervision = {{600'000'000'000}, {1'200'000'000'000}};
    return c;
}
inline std::vector<Event> accounting_events() {
    std::vector<Event> out;
    out.reserve(27);
    const auto add = [&](Event e) {
        e.sequence = out.size() + 1;
        out.push_back(e);
    };
    const auto market = [&](std::uint64_t seq, std::uint64_t t, bool long_bias) {
        Event e{};
        e.kind = EventKind::observation;
        e.available = second(t);
        e.observation = {{{1, 1, 1}, seq, e.available, e.available, Quality::valid, true},
                         {99'995'000},
                         {100'005'000},
                         long_bias ? Quantity{1000} : Quantity{100},
                         long_bias ? Quantity{100} : Quantity{1000}};
        add(e);
    };
    const auto submit = [&](std::uint64_t id, std::uint64_t decision, Side side, std::int64_t q,
                            std::uint64_t t) {
        Event e{};
        e.kind = EventKind::submit;
        e.available = second(t);
        e.order = {id, decision, {1, 1, 1}, side, {q}, e.available};
        add(e);
    };
    const auto response = [&](EventKind kind, std::uint64_t id, std::uint64_t t,
                              std::uint64_t venue = 0) {
        Event e{};
        e.kind = kind;
        e.available = second(t);
        e.reference = id;
        e.exchange = second(venue);
        add(e);
    };
    const auto fill = [&](std::uint64_t id, std::uint64_t order, std::int64_t q, std::uint64_t t) {
        Event e{};
        e.kind = EventKind::fill;
        e.available = second(t);
        e.fill = {id,         order,         {1, 1, 1},  {q}, {100 * money_scale},
                  {q * 1000}, second(t - 1), e.available};
        add(e);
    };
    market(1, 100, true);
    submit(1, 1, Side::buy, 12, 101);
    response(EventKind::transmitted, 1, 102);
    response(EventKind::accepted, 1, 103, 102);
    fill(1, 1, 12, 110);
    response(EventKind::timer, 0, 120);
    Event correction{};
    correction.kind = EventKind::fill_correction;
    correction.available = second(140);
    correction.correction = {
        1, 1, 0, 7, {1, 1, 1}, {8}, {99 * money_scale}, {8000}, correction.available};
    add(correction);
    constexpr Duration year{31'536'000'000'000'000};
    const auto interest = accrued_cash_charge({200'012'000}, 100'000'000, {30'000'000'000}, year);
    Event charge{};
    charge.kind = EventKind::cash_posting;
    charge.available = second(145);
    charge.cash = {1,
                   8,
                   0,
                   {1, 1, 1},
                   CashKind::debit_interest,
                   interest.value,
                   second(110),
                   second(140),
                   charge.available};
    add(charge);
    charge.available = second(146);
    charge.cash = {2,    8,           1,           {1, 1, 1},       CashKind::financing_adjustment,
                   {-4}, second(110), second(140), charge.available};
    add(charge);
    Event closure{};
    closure.kind = EventKind::order_closure;
    closure.available = second(150);
    closure.closure = {1, 9, 1, {1, 1, 1}, {8}, second(149), closure.available};
    add(closure);
    market(2, 151, true);
    Event reconcile{};
    reconcile.kind = EventKind::account_reconciliation;
    reconcile.available = second(152);
    reconcile.reconciliation = {1, 9, {1, 1, 1},   {207'991'985},      {8000}, {15}, {8}, 1, 1,
                                2, 0, second(150), reconcile.available};
    add(reconcile);
    market(3, 160, false);
    submit(2, 3, Side::sell, 12, 161);
    response(EventKind::transmitted, 2, 162);
    response(EventKind::accepted, 2, 163, 162);
    fill(2, 2, 12, 170);
    Event recall{};
    recall.kind = EventKind::borrow_update;
    recall.available = second(180);
    recall.borrow = {1, 10, 0, {1, 1, 1}, {0}, recall.available};
    add(recall);
    market(4, 181, false);
    submit(3, 4, Side::buy, 4, 182);
    response(EventKind::transmitted, 3, 183);
    response(EventKind::accepted, 3, 184, 183);
    fill(3, 3, 4, 190);
    const auto borrow =
        accrued_cash_charge({400 * money_scale}, 50'000'000, {20'000'000'000}, year);
    charge.available = second(200);
    charge.cash = {3,
                   8,
                   0,
                   {1, 1, 1},
                   CashKind::stock_borrow,
                   borrow.value,
                   second(170),
                   second(190),
                   charge.available};
    add(charge);
    const auto credit = accrued_cash_charge({1'007'975'985}, 20'000'000, {10'000'000'000}, year);
    charge.available = second(201);
    charge.cash = {4,
                   8,
                   0,
                   {1, 1, 1},
                   CashKind::credit_interest,
                   credit.value,
                   second(190),
                   second(200),
                   charge.available};
    add(charge);
    market(5, 202, true);
    reconcile.available = second(203);
    reconcile.reconciliation = {2, 9, {1, 1, 1},   {1'007'975'978},    {24000}, {22}, {0}, 3, 1,
                                4, 1, second(201), reconcile.available};
    add(reconcile);
    return out;
}
} // namespace research::qualification
