#include "research/session.hpp"
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
using namespace research;
namespace {
unsigned checks{};
void check(bool b, const char* s, int l) {
    ++checks;
    if (!b)
        throw std::runtime_error(std::string(s) + " line " + std::to_string(l));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
PipelineConfig config() {
    PipelineConfig c{};
    c.tracking.mode = Mode::parent_execution;
    c.tracking.max_child = {10};
    c.parent.source = 8;
    c.parent.decision_ttl = {10000};
    c.capital.enabled = true;
    c.capital.max_short = {10};
    c.accounting.correction_source = 7;
    c.accounting.reconciliation_source = 10;
    return c;
}
struct Driver {
    std::unique_ptr<SessionEngine> core;
    std::uint64_t seq{}, clock{100}, market_seq{};
    explicit Driver(PipelineConfig c = config()) : core(std::make_unique<SessionEngine>(c)) {}
    EventOutcome send(Event e) {
        e.sequence = ++seq;
        e.available = {++clock};
        return core->apply(e);
    }
    EventOutcome quote(bool full = true) {
        Event e{};
        e.kind = EventKind::observation;
        const Time t{clock + 1};
        e.observation = {{{1, 1, 1}, ++market_seq, t, t, Quality::valid, full},
                         {99'995'000},
                         {100'005'000},
                         {1000},
                         {100}};
        return send(e);
    }
    EventOutcome parent(std::uint64_t id = 1, std::int64_t q = 6, Side side = Side::buy,
                        Time deadline = {10000}, bool shorting = false) {
        Event e{};
        e.kind = EventKind::parent_start;
        e.parent = {id, 8, {1, 1, 1}, side, {q}, deadline, shorting};
        return send(e);
    }
    EventOutcome submit(std::uint64_t id, std::int64_t q, Side side = Side::buy,
                        std::uint64_t parent_id = 1) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {id,       core->last_outcome().decision.id, {1, 1, 1}, side, {q}, {clock + 1},
                   parent_id};
        return send(e);
    }
    EventOutcome response(EventKind kind, std::uint64_t id, Time exchange = {}) {
        Event e{};
        e.kind = kind;
        e.reference = id;
        e.exchange = exchange.value ? exchange : Time{clock + 1};
        return send(e);
    }
    EventOutcome fill(std::uint64_t id, std::uint64_t order, std::int64_t q, Time exchange = {}) {
        Event e{};
        e.kind = EventKind::fill;
        e.fill = {id,
                  order,
                  {1, 1, 1},
                  {q},
                  {100'005'000},
                  {q * 1000},
                  exchange.value ? exchange : Time{clock + 1},
                  {clock + 1}};
        return send(e);
    }
    EventOutcome reconcile() {
        quote();
        const auto a = core->account();
        Event e{};
        e.kind = EventKind::account_reconciliation;
        e.reconciliation = {seq + 1,
                            10,
                            {1, 1, 1},
                            a.cash,
                            a.fees,
                            a.financing,
                            a.position,
                            a.fill_count,
                            a.correction_count,
                            a.cash_posting_count,
                            core->borrow_revision(),
                            {clock},
                            {clock + 1}};
        return send(e);
    }
    EventOutcome correct(std::uint64_t id, std::uint64_t fillid, std::uint64_t revision,
                         std::int64_t q) {
        Event e{};
        e.kind = EventKind::fill_correction;
        e.correction = {id,         fillid,     revision, 7, {1, 1, 1}, {q}, {q ? 100'005'000 : 0},
                        {q * 1000}, {clock + 1}};
        return send(e);
    }
};
void flow() {
    Driver d;
    CHECK(d.core->valid_config());
    CHECK(d.quote().suggested_delta.value == 0);
    CHECK(d.parent().parent.available.value == 6);
    CHECK(d.submit(1, 4).parent.live.value == 4);
    CHECK(d.fill(1, 1, 2).parent.executed.value == 2);
    CHECK(d.core->parent().live.value == 2);
    CHECK(d.quote().suggested_delta.value == 2);
    CHECK(d.submit(2, 2).status == Status::ok);
    CHECK(d.fill(2, 1, 2).status == Status::ok);
    const auto done = d.fill(3, 2, 2);
    CHECK(done.parent.phase == ParentPhase::completed && done.parent.deadline_met);
    CHECK(done.account.position.value == 6 && done.account.fees.value == 6000);
    CHECK(done.account.cash.value == config().initial_cash.value - 600'036'000);
    CHECK(d.parent(2, 3, Side::sell).status == Status::ok);
    CHECK(d.core->parent(1).phase == ParentPhase::retired);
    CHECK(d.submit(3, 3, Side::sell, 2).status == Status::ok);
    CHECK(d.fill(4, 3, 3).parent.phase == ParentPhase::completed);
    CHECK(d.core->account().position.value == 3);
    auto c = config();
    c.forecast.imbalance_coefficient = std::numeric_limits<double>::quiet_NaN();
    c.target.risk_aversion = -1;
    Driver ignored(c);
    CHECK(ignored.core->valid_config());
    CHECK(ignored.quote().status == Status::ok);
    CHECK(ignored.parent().suggested_delta.value == 6);
    Driver duplicates;
    duplicates.quote();
    CHECK(duplicates.parent().status == Status::ok);
    CHECK(duplicates.parent().status == Status::duplicate);
    CHECK(duplicates.parent(1, 7).status == Status::conflict);
    CHECK(duplicates.parent(2).status == Status::wrong_state);
}
void constraints() {
    Driver d;
    d.quote();
    d.parent();
    CHECK(d.submit(1, 1, Side::sell).status == Status::wrong_state);
    CHECK(d.submit(1, 1, Side::buy, 99).status == Status::incompatible);
    CHECK(d.submit(1, 7).status == Status::infeasible);
    CHECK(d.submit(1, 6).status == Status::ok);
    CHECK(d.submit(2, 1).status == Status::infeasible);
    CHECK(d.response(EventKind::rejected, 1).parent.available.value == 6);
    CHECK(d.submit(2, 6).status == Status::ok);
    Driver shorted;
    shorted.quote();
    CHECK(shorted.parent(1, 6, Side::sell).suggested_delta.value == 0);
    CHECK(shorted.submit(1, 1, Side::sell).status == Status::infeasible);
    Driver allowed;
    allowed.quote();
    CHECK(allowed.parent(1, 6, Side::sell, {10000}, true).suggested_delta.value == -6);
    CHECK(allowed.submit(1, 6, Side::sell).status == Status::ok);
    CHECK(allowed.fill(1, 1, 6).account.position.value == -6);
    auto c = config();
    c.initial_cash = {250'000'000};
    Driver cash(c);
    cash.quote();
    CHECK(cash.parent().suggested_delta.value == 2);
    CHECK(cash.submit(1, 3).status == Status::infeasible);
    CHECK(cash.submit(1, 2).status == Status::ok);
    CHECK(cash.response(EventKind::cancel_request, 1).cancel_id == 1);
    const auto canceled = cash.response(EventKind::cancel_accepted, 1);
    CHECK(canceled.parent.escrow.value == 2);
    CHECK(canceled.account.pending_buy.value == 0);
    cash.quote();
    CHECK(cash.core->last_outcome().suggested_delta.value == 0);
    CHECK(cash.reconcile().parent.escrow.value == 0);
    CHECK(cash.core->last_outcome().suggested_delta.value == 2);
    auto invalid = config();
    invalid.capital.enabled = false;
    CHECK(!std::make_unique<SessionEngine>(invalid)->valid_config());
}
void retention() {
    Driver d;
    d.quote();
    for (std::uint64_t id = 1; id <= 256; ++id) {
        const auto side = id % 2 ? Side::buy : Side::sell;
        CHECK(d.parent(id, 1, side).status == Status::ok);
        CHECK(d.submit(id, 1, side, id).status == Status::ok);
        CHECK(d.fill(id, id, 1).parent.phase == ParentPhase::completed);
    }
    CHECK(d.parent(257, 1).status == Status::capacity);
    CHECK(d.core->parent().mandate.id == 256 && d.core->parent(1).executed.value == 1);
    CHECK(d.parent(1, 1).status == Status::duplicate && d.core->parent().mandate.id == 256);
}
void cancel() {
    Driver d;
    d.quote();
    d.parent();
    d.submit(1, 4);
    d.fill(1, 1, 1);
    const auto cancel = d.response(EventKind::cancel_request, 1);
    CHECK(cancel.cancel_id == 1);
    CHECK(d.response(EventKind::cancel_accepted, 1).parent.escrow.value == 3);
    d.quote();
    CHECK(d.core->last_outcome().suggested_delta.value == 2);
    CHECK(d.submit(2, 3).status == Status::infeasible);
    CHECK(d.submit(2, 2).status == Status::ok);
    const auto cutoff = d.core->cancel(1)->exchange;
    CHECK(d.fill(2, 1, 2, cutoff).parent.escrow.value == 1);
    CHECK(d.fill(3, 2, 2).parent.executed.value == 5);
    CHECK(d.core->parent().available.value == 0);
    CHECK(d.reconcile().parent.available.value == 1);
    CHECK(d.submit(3, 1).status == Status::ok);
    CHECK(d.fill(4, 3, 1).parent.phase == ParentPhase::completed);
    Driver stopped;
    stopped.quote();
    stopped.parent();
    stopped.submit(1, 4);
    Event e{};
    e.kind = EventKind::parent_cancel;
    e.parent_cancel = {1, 8, {1, 1, 1}};
    CHECK(stopped.send(e).generated_cancels == 1);
    CHECK(stopped.core->parent().phase == ParentPhase::stopping);
    CHECK(stopped.response(EventKind::cancel_accepted, 1).parent.escrow.value == 4);
    CHECK(stopped.parent(2).status == Status::wrong_state);
    CHECK(stopped.reconcile().parent.phase == ParentPhase::canceled);
    CHECK(stopped.parent(2).status == Status::ok);
}
void deadline() {
    Driver d;
    d.quote();
    d.parent(1, 6, Side::buy, {110});
    d.submit(1, 6);
    d.clock = 109;
    const auto due = d.response(EventKind::timer, 0);
    CHECK(due.parent.stop == ParentStop::deadline && due.generated_cancels == 1);
    CHECK(d.submit(2, 1).status == Status::wrong_state);
    const auto late = d.fill(1, 1, 6, {109});
    CHECK(late.parent.phase == ParentPhase::completed && late.parent.deadline_met);
    CHECK(late.parent.on_time.value == 6);
    Driver missed;
    missed.quote();
    missed.parent(1, 6, Side::buy, {110});
    missed.submit(1, 6);
    missed.clock = 110;
    const auto after = missed.fill(1, 1, 6, {111});
    CHECK(after.parent.phase == ParentPhase::completed && !after.parent.deadline_met &&
          after.parent.on_time.value == 0);
    Driver empty;
    empty.quote();
    empty.parent(1, 6, Side::buy, {105});
    empty.clock = 104;
    CHECK(empty.response(EventKind::timer, 0).parent.phase == ParentPhase::expired);
    CHECK(empty.core->account().fill_count == 0 && empty.core->parent().remaining.value == 6);
}
void corrections() {
    Driver d;
    d.quote();
    d.parent();
    d.submit(1, 6);
    d.fill(1, 1, 6);
    const auto busted = d.correct(1, 1, 0, 4);
    CHECK(busted.status == Status::ok && busted.parent.executed.value == 4 &&
          busted.parent.on_time.value == 4);
    CHECK(busted.parent.live.value == 2 && !busted.permission.may_increase);
    CHECK(d.response(EventKind::cancel_accepted, 1).parent.escrow.value == 2);
    CHECK(d.reconcile().parent.available.value == 2);
    CHECK(d.submit(2, 2).status == Status::ok);
    CHECK(d.fill(2, 2, 2).parent.phase == ParentPhase::completed);
    CHECK(d.parent(2, 2).status == Status::ok);
    const auto history = d.correct(2, 1, 1, 3);
    CHECK(history.status == Status::ok && history.action_status == Status::conflict);
    CHECK(history.account.position.value == 5 && d.core->parent(1).executed.value == 5);
    CHECK(!history.permission.may_increase);
    CHECK(d.submit(3, 1, Side::buy, 2).status != Status::ok);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g(argv[1]);
        if (g == "flow")
            flow();
        else if (g == "constraints") {
            constraints();
            retention();
        } else if (g == "cancel")
            cancel();
        else if (g == "deadline")
            deadline();
        else if (g == "corrections")
            corrections();
        else
            return 2;
        std::cout << g << ": " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
