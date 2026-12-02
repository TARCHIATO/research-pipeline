#pragma once
#include "research/events.hpp"
#include <vector>
namespace research::qualification {
inline PipelineConfig recovery_config() {
    PipelineConfig c{};
    c.forecast.imbalance_coefficient = .1;
    c.supervision = {{10}, {20}};
    c.order_latency = {1};
    return c;
}
inline std::vector<Event> recovery_events() {
    std::vector<Event> out;
    out.reserve(20);
    const auto add = [&](Event e) {
        e.sequence = out.size() + 1;
        out.push_back(e);
    };
    const auto market = [&](std::uint64_t seq, Time t) {
        Event e{};
        e.kind = EventKind::observation;
        e.available = t;
        e.observation = {{{1, 1, 1}, seq, t, t, Quality::valid, true},
                         {99'995'000},
                         {100'005'000},
                         {1000},
                         {100}};
        add(e);
    };
    const auto submit = [&](std::uint64_t id, std::uint64_t decision, std::int64_t q, Time t) {
        Event e{};
        e.kind = EventKind::submit;
        e.available = t;
        e.order = {id, decision, {1, 1, 1}, Side::buy, {q}, t};
        add(e);
    };
    const auto response = [&](EventKind kind, std::uint64_t id, Time t, Time venue = Time{}) {
        Event e{};
        e.kind = kind;
        e.available = t;
        e.reference = id;
        e.exchange = venue;
        add(e);
    };
    const auto fill = [&](std::uint64_t id, std::int64_t q, Time t, Time venue) {
        Event e{};
        e.kind = EventKind::fill;
        e.available = t;
        e.fill = {id, 1, {1, 1, 1}, {q}, {100 * money_scale}, {q * 1000}, venue, t};
        add(e);
    };
    market(1, {100});
    submit(1, 1, 6, {101});
    response(EventKind::transmitted, 1, {102});
    response(EventKind::accepted, 1, {103}, {102});
    fill(1, 2, {104}, {103});
    response(EventKind::timer, 0, {200});
    fill(2, 1, {201}, {105});
    market(2, {202});
    response(EventKind::cancel_transmitted, 1, {203});
    response(EventKind::cancel_accepted, 1, {204}, {201});
    fill(3, 1, {205}, {200});
    response(EventKind::timer, 0, {206});
    market(3, {207});
    auto duplicate = out[10];
    duplicate.available = {208};
    add(duplicate);
    response(EventKind::timer, 0, {209});
    submit(2, 3, 4, {210});
    response(EventKind::cancel_request, 2, {211});
    response(EventKind::rejected, 2, {212}, {211});
    response(EventKind::cancel_rejected, 2, {213}, {211});
    auto conflict = out[10];
    conflict.available = {214};
    conflict.fill.price.value++;
    add(conflict);
    return out;
}
} // namespace research::qualification
