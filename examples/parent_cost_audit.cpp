#include "research/build.hpp"
#include "research/journal.hpp"
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
namespace {
using namespace research;
PipelineConfig config() {
    PipelineConfig c{};
    c.initial_cash = {1000 * money_scale};
    c.tracking.mode = Mode::parent_execution;
    c.tracking.max_child = {4};
    c.parent.source = 8;
    c.capital.enabled = true;
    c.capital.max_short = {20};
    c.accounting = {7, 8, 9};
    c.fee_per_asset = {10};
    c.cost_runtime = {true, 901, 1, {0}, {1030}, {0}, {.03, .04, 100, 100, .005, .003, {10}}};
    return c;
}
void header() {
    std::cout
        << "event,kind,time,bid,ask,reference,side,order_quantity,fill_quantity,fill_price,fill_"
           "fee,parent_id,parent_quantity,parent_phase,executed,live,escrow,remaining,available,"
           "parent_cost_status,horizon,terminal,entry,adjustment,exit,borrow,total,cash,position,"
           "fees,financing,pending_buy,pending_sell,suggested,cost_status,cancel_id,cancel_order,"
           "generated_cancels,unresolved,digest\n";
}
void row(const Event& e, const EventOutcome& o, const Observation& q, const SessionEngine& core) {
    const auto& p = o.parent_cost;
    auto side = e.kind == EventKind::fill           ? core.order(e.fill.order_id)->request.side
                : e.kind == EventKind::parent_start ? e.parent.side
                                                    : e.order.side;
    const auto reference = e.kind == EventKind::fill            ? e.fill.order_id
                           : e.kind == EventKind::submit        ? e.order.id
                           : e.kind == EventKind::order_closure ? e.closure.order_id
                           : e.kind == EventKind::parent_start  ? e.parent.id
                           : e.kind == EventKind::parent_cancel ? e.parent_cancel.parent_id
                                                                : e.reference;
    const auto* cancel = o.cancel_id ? core.cancel(o.cancel_id) : nullptr;
    std::cout << e.sequence << ',' << static_cast<unsigned>(e.kind) << ',' << e.available.value
              << ',' << q.bid.value << ',' << q.ask.value << ',' << reference << ','
              << static_cast<unsigned>(side) << ',' << e.order.quantity.value << ','
              << e.fill.quantity.value << ',' << e.fill.price.value << ',' << e.fill.fees.value
              << ',' << o.parent.mandate.id << ',' << o.parent.mandate.quantity.value << ','
              << static_cast<unsigned>(o.parent.phase) << ',' << o.parent.executed.value << ','
              << o.parent.live.value << ',' << o.parent.escrow.value << ','
              << o.parent.remaining.value << ',' << o.parent.available.value << ','
              << static_cast<unsigned>(p.status) << ',' << p.horizon.value << ','
              << p.terminal.value << ',' << p.projected.entry << ',' << p.projected.readjustment
              << ',' << p.projected.exit << ',' << p.projected.borrow << ',' << p.projected.total
              << ',' << o.account.cash.value << ',' << o.account.position.value << ','
              << o.account.fees.value << ',' << o.account.financing.value << ','
              << o.account.pending_buy.value << ',' << o.account.pending_sell.value << ','
              << o.suggested_delta.value << ',' << static_cast<unsigned>(o.cost_status) << ','
              << o.cancel_id << ',' << (cancel ? cancel->order_id : 0) << ',' << o.generated_cancels
              << ',' << o.unresolved_cancels << ',' << o.digest << '\n';
}
void matrix() {
    std::cout << "side,current,quantity,executed,live,escrow,remaining,available,time,spread,"
                 "status,horizon,terminal,entry,adjustment,exit,borrow,total\n";
    for (int side = 0; side < 2; ++side)
        for (int pos = -8; pos <= 8; ++pos)
            for (int done = 0; done <= 5; ++done)
                for (auto now : {1000ULL, 1000000000ULL, 1500000000ULL})
                    for (auto spread : {0, 2000})
                        for (int committed = 0; committed <= 1; ++committed) {
                            auto cfg = config().cost_runtime;
                            cfg.valid_until = {3000000000ULL};
                            ParentView p{};
                            p.mandate = {
                                1,   8, {1, 1, 1}, static_cast<Side>(side), {10}, {2000000000ULL},
                                true};
                            p.phase = ParentPhase::active;
                            p.executed = {done};
                            p.live = p.escrow = {committed};
                            p.remaining = {10 - done};
                            p.available = {10 - done - 2 * committed};
                            Account a{};
                            a.position = {pos};
                            Observation q{{{1, 1, 1}, 1, {now}, {now}, Quality::valid, true},
                                          {100 * money_scale},
                                          {100 * money_scale + spread},
                                          {160},
                                          {40}};
                            const auto r = project_parent_costs(p, a, q, {now}, cfg);
                            std::cout << side << ',' << pos << ",10," << done << ',' << committed
                                      << ',' << committed << ',' << p.remaining.value << ','
                                      << p.available.value << ',' << now << ',' << spread << ','
                                      << static_cast<unsigned>(r.status) << ',' << r.horizon.value
                                      << ',' << r.terminal.value << ',' << r.projected.entry << ','
                                      << r.projected.readjustment << ',' << r.projected.exit << ','
                                      << r.projected.borrow << ',' << r.projected.total << '\n';
                        }
}
void trace(const char* path) {
    auto j = DurableSession::create(path, config());
    Observation q{};
    std::uint64_t seq{};
    header();
    const auto emit = [&](Event e, std::uint64_t time) {
        e.sequence = ++seq;
        e.available = {time};
        if (e.kind == EventKind::fill)
            e.fill.available = e.available;
        auto out = j->append(e);
        if (!out.committed || out.outcome.status != Status::ok ||
            out.outcome.action_status != Status::ok || out.outcome.reconciliation_required)
            throw std::runtime_error("event " + std::to_string(seq));
        row(e, out.outcome, q, j->engine());
    };
    const auto quote = [&](std::uint64_t n, std::uint64_t time) {
        Event e{};
        e.kind = EventKind::observation;
        q = {{{1, 1, 1}, n, {time}, {time}, Quality::valid, true},
             {99990000},
             {100010000},
             {1000},
             {1000}};
        e.observation = q;
        emit(e, time);
    };
    const auto parent = [&](std::uint64_t id, Side side, std::int64_t qty, std::uint64_t t) {
        Event e{};
        e.kind = EventKind::parent_start;
        e.parent = {id, 8, {1, 1, 1}, side, {qty}, {2000000000ULL}, true};
        emit(e, t);
    };
    const auto submit = [&](std::uint64_t id, Side side, std::int64_t qty, std::uint64_t t) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {id,  j->engine().last_outcome().decision.id, {1, 1, 1}, side, {qty},
                   {t}, j->engine().parent().mandate.id};
        emit(e, t);
    };
    const auto response = [&](EventKind kind, std::uint64_t ref, std::uint64_t t,
                              std::uint64_t ex) {
        Event e{};
        e.kind = kind;
        e.reference = ref;
        e.exchange = {ex};
        emit(e, t);
    };
    const auto fill = [&](std::uint64_t id, std::uint64_t order, std::int64_t qty, std::uint64_t t,
                          std::uint64_t ex, Price price) {
        Event e{};
        e.kind = EventKind::fill;
        e.fill = {id, order, {1, 1, 1}, {qty}, price, {qty * 10}, {ex}, {t}};
        emit(e, t);
    };
    const auto close = [&](std::uint64_t id, std::uint64_t order, std::int64_t filled,
                           std::uint64_t t) {
        Event e{};
        e.kind = EventKind::order_closure;
        e.closure = {id, 9, order, {1, 1, 1}, {filled}, {t - 1}, {t}};
        emit(e, t);
    };
    const auto reconcile = [&](std::uint64_t id, std::uint64_t t) {
        auto a = j->engine().account();
        Event e{};
        e.kind = EventKind::account_reconciliation;
        e.reconciliation = {id,
                            9,
                            {1, 1, 1},
                            a.cash,
                            a.fees,
                            a.financing,
                            a.position,
                            a.fill_count,
                            a.correction_count,
                            a.cash_posting_count,
                            j->engine().borrow_revision(),
                            {t - 1},
                            {t}};
        emit(e, t);
    };
    quote(1, 1000);
    parent(1, Side::sell, 6, 1001);
    submit(1, Side::sell, 4, 1002);
    response(EventKind::transmitted, 1, 1003, 0);
    response(EventKind::accepted, 1, 1004, 1003);
    fill(1, 1, 2, 1005, 1004, q.bid);
    response(EventKind::cancel_request, 1, 1006, 0);
    response(EventKind::cancel_transmitted, 1, 1007, 0);
    response(EventKind::cancel_accepted, 1, 1008, 1007);
    fill(2, 1, 1, 1009, 1006, q.bid);
    close(1, 1, 3, 1010);
    quote(2, 1011);
    reconcile(1, 1012);
    submit(2, Side::sell, 3, 1013);
    response(EventKind::transmitted, 2, 1014, 0);
    response(EventKind::accepted, 2, 1015, 1014);
    fill(3, 2, 3, 1016, 1015, q.bid);
    parent(2, Side::buy, 4, 1017);
    submit(3, Side::buy, 4, 1018);
    response(EventKind::transmitted, 3, 1019, 0);
    response(EventKind::accepted, 3, 1020, 1019);
    response(EventKind::timer, 0, 1031, 0);
    response(EventKind::cancel_transmitted, 2, 1032, 0);
    fill(4, 3, 2, 1033, 1030, q.ask);
    response(EventKind::cancel_accepted, 2, 1034, 1032);
    Event e{};
    e.kind = EventKind::parent_cancel;
    e.parent_cancel = {2, 8, {1, 1, 1}};
    emit(e, 1035);
    close(2, 3, 2, 1036);
    quote(3, 1037);
    reconcile(2, 1038);
}
void replay(const char* path) {
    auto j = DurableSession::open(path);
    auto core = std::make_unique<SessionEngine>(j->engine().config());
    std::uint64_t cursor{};
    Observation q{};
    header();
    while (true) {
        auto e = j->read_event(cursor);
        if (e.status == Status::unavailable)
            break;
        if (!e)
            throw std::runtime_error("read event");
        if (e.value.kind == EventKind::observation)
            q = e.value.observation;
        auto out = core->apply(e.value);
        if (!out.consumed)
            throw std::runtime_error("replay");
        row(e.value, out, q, *core);
    }
    if (core->digest() != j->engine().digest())
        throw std::runtime_error("replay digest");
}
} // namespace
int main(int argc, char** argv) {
    try {
        std::cout << std::setprecision(17);
        if (argc == 2 && std::string_view(argv[1]) == "matrix") {
            matrix();
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "trace") {
            trace(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "replay") {
            replay(argv[2]);
            return 0;
        }
        throw std::runtime_error("matrix | trace NEW_JOURNAL | replay JOURNAL");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
