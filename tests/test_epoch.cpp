#include "research/session.hpp"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
namespace {
using namespace research;
unsigned checks{};
void check(bool b, const char* expr, int l) {
    ++checks;
    if (!b)
        throw std::runtime_error(std::string(expr) + " line " + std::to_string(l));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
PipelineConfig config() {
    PipelineConfig c{};
    c.epoch_source = 11;
    c.accounting = {7, 8, 9};
    c.capital = {true, {1}, {0}, 1'000'000, 500'000, 0, 10};
    c.forecast.imbalance_coefficient = .1;
    return c;
}
struct Driver {
    std::unique_ptr<SessionEngine> core;
    std::uint64_t time{100}, seq{}, market{};
    explicit Driver(PipelineConfig c = config()) : core(std::make_unique<SessionEngine>(c)) {}
    EventOutcome send(Event e) {
        e.sequence = ++seq;
        e.available = {++time};
        return core->apply(e);
    }
    EventOutcome quote(bool shorted = false) {
        Event e{};
        e.kind = EventKind::observation;
        const Time t{time + 1};
        e.observation = {{core->market_identity(), ++market, t, t, Quality::valid, true},
                         {99'995'000},
                         {100'005'000},
                         {shorted ? 100 : 1000},
                         {shorted ? 1000 : 100}};
        return send(e);
    }
    EventOutcome begin(std::uint64_t id = 1, std::uint64_t generation = 2,
                       std::uint64_t supersedes = 0) {
        Event e{};
        e.kind = EventKind::epoch_begin;
        e.epoch = {id,        11, {1, 1, 1}, core->market_identity(), {generation, generation, 1},
                   supersedes};
        market = 0;
        return send(e);
    }
    EventOutcome commit(std::uint64_t id = 1) {
        Event e{};
        e.kind = EventKind::epoch_commit;
        e.epoch_commit = {id, 11, {1, 1, 1}};
        return send(e);
    }
    EventOutcome submit(std::uint64_t id, std::int64_t q, Side side = Side::buy,
                        std::uint64_t parent = 0) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {id, core->last_outcome().decision.id, {1, 1, 1}, side, {q}, {time + 1}, parent};
        return send(e);
    }
    EventOutcome fill(std::uint64_t id, std::uint64_t oid, std::int64_t q, Time exchange = {}) {
        Event e{};
        e.kind = EventKind::fill;
        e.fill = {id,
                  oid,
                  {1, 1, 1},
                  {q},
                  {100'005'000},
                  {q * 1000},
                  exchange.value ? exchange : Time{time + 1},
                  {time + 1}};
        return send(e);
    }
    EventOutcome response(EventKind kind, std::uint64_t id) {
        Event e{};
        e.kind = kind;
        e.reference = id;
        e.exchange = {time + 1};
        return send(e);
    }
    EventOutcome reconcile() {
        const auto a = core->account();
        Event e{};
        e.kind = EventKind::account_reconciliation;
        e.reconciliation = {seq + 1,
                            9,
                            {1, 1, 1},
                            a.cash,
                            a.fees,
                            a.financing,
                            a.position,
                            a.fill_count,
                            a.correction_count,
                            a.cash_posting_count,
                            core->borrow_revision(),
                            {time},
                            {time + 1}};
        return send(e);
    }
    EventOutcome vote(std::int64_t q) {
        Event e{};
        e.kind = EventKind::native_control;
        e.native = {core->native_counter() + 1,
                    6,
                    {1, 1, 1},
                    core->sequence(),
                    core->last_outcome().decision.basis.sequence,
                    core->last_outcome().decision.id,
                    {time + 1000},
                    {q},
                    Status::ok};
        return send(e);
    }
};
void flow() {
    auto c = config();
    c.tracking.mode = Mode::parent_execution;
    c.parent.source = 8;
    Driver d(c);
    d.quote();
    Event mandate{};
    mandate.kind = EventKind::parent_start;
    mandate.parent = {42, 8, c.identity, Side::buy, {6}, {10000}, false};
    CHECK(d.send(mandate).status == Status::ok);
    CHECK(d.submit(1, 4, Side::buy, 42).status == Status::ok);
    d.fill(1, 1, 2);
    const auto cash = d.core->account().cash;
    auto begun = d.begin();
    CHECK(begun.status == Status::ok && begun.generated_cancels == 1 &&
          begun.epoch.phase == EpochPhase::pending);
    CHECK(d.core->config().identity == Identity{1, 1, 1} &&
          d.core->market_identity() == Identity{2, 2, 1});
    CHECK(d.submit(2, 1, Side::buy, 42).status != Status::ok);
    CHECK(d.commit().status == Status::unavailable);
    CHECK(d.quote().status == Status::ok);
    CHECK(d.response(EventKind::cancel_accepted, 1).parent.escrow.value == 2);
    const auto cutoff = d.core->cancel(1)->exchange;
    CHECK(d.commit().status == Status::unavailable);
    CHECK(d.reconcile().parent.escrow.value == 0);
    CHECK(d.commit().status == Status::ok);
    CHECK(d.core->account().cash == cash && d.core->parent().executed.value == 2 &&
          d.core->parent().mandate.deadline.value == 10000);
    CHECK(d.commit().status == Status::duplicate);
    const auto late = d.fill(2, 1, 1, cutoff);
    CHECK(late.status == Status::ok && late.action_status == Status::conflict &&
          late.account.position.value == 3);
    CHECK(!late.permission.may_increase);
    d.quote();
    CHECK(d.reconcile().status == Status::ok);
    CHECK(d.submit(2, 3, Side::buy, 42).status == Status::ok);
    CHECK(d.fill(3, 2, 3).parent.phase == ParentPhase::completed);
    CHECK(d.core->account().position.value == 6 && d.core->account().fees.value == 6000);
    CHECK(d.core->order(1)->request.identity == Identity{1, 1, 1});
}
void quota() {
    auto c = config();
    c.native_control = {true, 6, {10000}, {100}};
    Driver d(c);
    d.quote();
    CHECK(d.vote(3).status == Status::ok);
    const auto grant = d.core->native_grant_time();
    CHECK(d.submit(1, 2).status == Status::ok);
    d.fill(1, 1, 2);
    d.begin();
    d.quote();
    CHECK(d.vote(0).status == Status::ok);
    CHECK(d.vote(1).status == Status::infeasible);
    CHECK(d.core->native_grant_time() == grant);
    CHECK(d.reconcile().status == Status::ok);
    CHECK(d.commit().status == Status::ok && d.core->last_outcome().native_remaining.value == 0);
    CHECK(d.vote(1).status == Status::infeasible);
    d.time = 250;
    d.quote();
    CHECK(d.vote(1).status == Status::ok);
    CHECK(d.core->last_outcome().suggested_delta.value == 1);
    const auto resumed_grant = d.core->native_grant_time();
    const auto verified = d.reconcile();
    CHECK(verified.status == Status::ok && verified.native_remaining.value == 0 &&
          !verified.permission.may_increase);
    CHECK(d.submit(2, 1).status == Status::unavailable);
    CHECK(d.core->native_grant_time() == resumed_grant);
}
void risk() {
    auto c = config();
    Driver d(c);
    d.quote(true);
    CHECK(d.submit(1, 1, Side::sell).status == Status::ok);
    CHECK(d.fill(1, 1, 1).account.position.value == -1);
    Event recall{};
    recall.kind = EventKind::borrow_update;
    recall.borrow = {1, 10, 0, c.identity, {0}, {d.time + 1}};
    CHECK(d.send(recall).capital.breached);
    CHECK(d.begin().status == Status::ok);
    d.quote(true);
    CHECK(d.reconcile().status == Status::ok);
    const auto activated = d.commit();
    CHECK(activated.status == Status::ok && !activated.permission.may_increase &&
          activated.permission.may_reduce);
    CHECK(activated.capital.short_gap.value == 1);
    CHECK(d.submit(2, 1, Side::buy).status == Status::ok);
    CHECK(d.fill(2, 2, 1).account.position.value == 0);
    auto loss = config();
    loss.drawdown_limit = {1};
    Driver dd(loss);
    dd.quote();
    dd.submit(1, 1);
    CHECK(!dd.fill(1, 1, 1).permission.may_increase);
    dd.begin();
    dd.quote();
    CHECK(dd.reconcile().status == Status::ok);
    CHECK(!dd.commit().permission.may_increase);
    CHECK(dd.core->account().position.value == 1 && dd.core->account().fees.value == 1000);
}
void protocol() {
    for (const auto kind : {EventKind::epoch_begin, EventKind::epoch_commit}) {
        Event e{};
        e.kind = kind;
        e.sequence = 1;
        e.available = {100};
        e.epoch = {1, 11, {1, 1, 1}, {1, 1, 1}, {2, 2, 1}, 0};
        e.epoch_commit = {1, 11, {1, 1, 1}};
        const auto a = encode_event(e);
        CHECK(a);
        const auto d = decode_event(a.value.view());
        CHECK(d);
        const auto b = encode_event(d.value);
        CHECK(b && b.value.size == a.value.size &&
              std::equal(a.value.view().begin(), a.value.view().end(), b.value.view().begin()));
        for (std::size_t n = 0; n < a.value.size; ++n)
            CHECK(!decode_event(a.value.view().first(n)));
    }
    auto c = config();
    const auto bytes = encode_config(c);
    CHECK(bytes && bytes.value.size == 378);
    CHECK(decode_config(bytes.value.view()).value.epoch_source == 11);
}
void supersede() {
    Driver d;
    d.quote();
    CHECK(d.begin().status == Status::ok);
    CHECK(d.begin(2, 3, 0).status == Status::incompatible);
    CHECK(d.core->market_identity().generation == 2);
    CHECK(d.begin(2, 3, 1).status == Status::ok);
    CHECK(d.core->epoch(1).phase == EpochPhase::superseded);
    CHECK(d.commit(1).status == Status::wrong_state);
    Event duplicate{};
    duplicate.kind = EventKind::epoch_begin;
    duplicate.epoch = {1, 11, {1, 1, 1}, {1, 1, 1}, {2, 2, 1}, 0};
    CHECK(d.send(duplicate).status == Status::duplicate);
    CHECK(d.core->market_identity().generation == 3);
    d.quote();
    CHECK(d.reconcile().status == Status::ok);
    CHECK(d.commit(2).status == Status::ok);
    CHECK(d.begin(3, 2).status == Status::incompatible);
    Event forged{};
    forged.kind = EventKind::epoch_begin;
    forged.epoch = {3, 99, {1, 1, 1}, {3, 3, 1}, {4, 4, 1}, 0};
    CHECK(d.send(forged).status == Status::incompatible);
    CHECK(d.core->market_identity().generation == 3);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g(argv[1]);
        if (g == "flow")
            flow();
        else if (g == "quota")
            quota();
        else if (g == "risk")
            risk();
        else if (g == "protocol")
            protocol();
        else if (g == "supersede")
            supersede();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
