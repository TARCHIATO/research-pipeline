#include "research/outbox.hpp"
#include "research/session.hpp"
#include <iostream>
#include <memory>
#include <stdexcept>
namespace {
using namespace research;
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
PipelineConfig config(bool hold = true) {
    PipelineConfig c{};
    c.supervision = {{5}, {20}};
    c.forecast.ttl = {100};
    c.forecast.imbalance_coefficient = .1;
    c.capital = {true, {40}, {0}, 1000000, 500000, 1000, 0};
    c.tracking.max_child = {10};
    c.target.limit = {40};
    c.risk.max_position = {40};
    c.accounting = {7, 8, 9};
    c.fallback.reducing_hold = {hold ? 10U : 0U};
    return c;
}
struct Driver {
    std::unique_ptr<SessionEngine> core;
    explicit Driver(PipelineConfig c = config()) : core(std::make_unique<SessionEngine>(c)) {}
    EventOutcome event(Event e, Time now) {
        e.sequence = core->sequence() + 1;
        e.available = now;
        return core->apply(e);
    }
    EventOutcome market(Time t, std::uint64_t seq, bool buy) {
        Event e{};
        e.kind = EventKind::observation;
        e.observation = {{{1, 1, 1}, seq, t, t, Quality::valid, true},
                         {99995000},
                         {100005000},
                         {buy ? 1000 : 100},
                         {buy ? 100 : 1000}};
        return event(e, t);
    }
    EventOutcome submit(std::uint64_t id, Side side, std::int64_t q, Time t) {
        Event e{};
        e.kind = EventKind::submit;
        e.order = {id, core->last_outcome().decision.id, {1, 1, 1}, side, {q}, t};
        return event(e, t);
    }
    void seed(bool long_position = true, std::int64_t q = 4) {
        CHECK(market({100}, 1, long_position).status == Status::ok);
        CHECK(submit(1, long_position ? Side::buy : Side::sell, q, {101}).status == Status::ok);
        Event f{};
        f.kind = EventKind::fill;
        f.fill = {1,          1,     {1, 1, 1}, {q}, {long_position ? 100005000 : 99995000},
                  {q * 1000}, {101}, {102}};
        CHECK(event(f, {102}).status == Status::ok);
        CHECK(market({200}, 2, !long_position).status == Status::ok);
    }
};
void envelope() {
    for (std::int64_t q = -8; q <= 8; ++q)
        for (std::int64_t b = 0; b <= 12; ++b)
            for (std::int64_t s = 0; s <= 12; ++s) {
                Account a{};
                a.position = {q};
                a.pending_buy = {b};
                a.pending_sell = {s};
                const auto e = exposure_envelope(a);
                std::int64_t lo = q, hi = q;
                bool buy = q < 0, sell = q > 0;
                for (std::int64_t x = 0; x <= b; ++x) {
                    hi = std::max(hi, q + x);
                    if (q + x > 0)
                        buy = false;
                }
                for (std::int64_t x = 0; x <= s; ++x) {
                    lo = std::min(lo, q - x);
                    if (q - x < 0)
                        sell = false;
                }
                CHECK(e.status == Status::ok && e.minimum.value == lo && e.maximum.value == hi);
                CHECK(e.buy_reduces == buy && e.sell_reduces == sell);
            }
    Account a{};
    a.position = {INT64_MIN};
    a.pending_sell = {1};
    CHECK(exposure_envelope(a).status == Status::overflow);
    a = {};
    a.position = {INT64_MAX};
    a.pending_buy = {1};
    CHECK(exposure_envelope(a).status == Status::overflow);
    a = {};
    a.pending_buy = {-1};
    CHECK(exposure_envelope(a).status == Status::invalid);
}
void lifecycle() {
    for (const bool hold : {false, true})
        for (const bool long_position : {false, true}) {
            Driver d(config(hold));
            d.seed(long_position);
            const auto side = long_position ? Side::sell : Side::buy;
            CHECK(d.submit(2, side, 4, {201}).status == Status::ok);
            CHECK(d.core->transmission_deadline(2).value.value == (hold ? 215U : 205U));
            const auto seq = d.core->sequence(), digest = d.core->digest();
            const auto projected = d.core->safety({206});
            CHECK(projected.hold_reductions == hold && !projected.permission.may_increase &&
                  projected.permission.may_reduce);
            CHECK(d.core->safety({204}).permission.may_increase);
            CHECK(d.core->sequence() == seq && d.core->digest() == digest &&
                  d.core->now().value == 201);
            CHECK(d.core->transmission_status(2, {206}) == (hold ? Status::ok : Status::stale));
            auto out = d.event({}, {206});
            CHECK(out.generated_cancels == (hold ? 0U : 1U));
            CHECK(d.core->next_wakeup().value.value == (hold ? 216U : 221U));
            Event f{};
            f.kind = EventKind::fill;
            f.fill = {2,      2,     {1, 1, 1}, {1}, {long_position ? 99995000 : 100005000},
                      {1000}, {202}, {207}};
            CHECK(d.event(f, {207}).status == Status::ok);
            CHECK(d.core->account().position.value == (long_position ? 3 : -3));
            CHECK(d.event({}, {215}).generated_cancels == 0);
            out = d.event({}, {216});
            CHECK(out.generated_cancels == (hold ? 1U : 0U));
            CHECK(!out.safety.hold_reductions && out.unresolved_cancels == 1);
            CHECK(out.account.pending_buy.value == (long_position ? 0 : 3) &&
                  out.account.pending_sell.value == (long_position ? 3 : 0));
            f.fill.id = 3;
            f.fill.exchange = {214};
            f.fill.available = {217};
            CHECK(d.event(f, {217}).status == Status::ok); // even after the hold lease expires
            CHECK(d.event(f, {218}).status == Status::duplicate);
            Event ack{};
            ack.kind = EventKind::cancel_accepted;
            ack.reference = 1;
            ack.exchange = {216};
            CHECK(d.event(ack, {219}).status == Status::ok);
            CHECK(d.core->account().position.value == (long_position ? 2 : -2));
            CHECK(d.core->account().pending_buy.value == 0 &&
                  d.core->account().pending_sell.value == 0);
        }
}
void dependencies() {
    auto c = config();
    c.forecast.ttl = {7};
    Driver target(c);
    target.seed();
    CHECK(target.submit(2, Side::sell, 4, {201}).status == Status::ok);
    CHECK(target.core->transmission_deadline(2).value.value == 207);
    CHECK(target.event({}, {206}).generated_cancels == 0);
    CHECK(target.event({}, {208}).generated_cancels == 1 &&
          !target.core->safety({208}).permission.may_reduce);
    Driver changed;
    changed.seed();
    CHECK(changed.submit(2, Side::sell, 4, {201}).status == Status::ok);
    CHECK(changed.market({204}, 3, false).status == Status::ok);
    CHECK(changed.event({}, {210}).generated_cancels ==
          1); // no renewing an old order via a new quote
    c = config();
    c.fallback.reducing_hold = {16};
    auto invalid = std::make_unique<SessionEngine>(c);
    CHECK(!invalid->valid_config());
    auto encoded = encode_config(config());
    CHECK(encoded && encoded.value.size == 378);
    CHECK(decode_config(encoded.value.view()).value.fallback.reducing_hold.value == 10);
    c = config();
    c.supervision = {{0}, {UINT64_MAX}};
    c.fallback.reducing_hold = {UINT64_MAX};
    c.forecast.ttl = {1};
    Driver extreme(c);
    CHECK(extreme.market({UINT64_MAX - 2}, 1, true).status == Status::ok);
    CHECK(extreme.core->safety({UINT64_MAX}).hold_until.value == UINT64_MAX - 1);
    CHECK(!extreme.core->safety({UINT64_MAX}).permission.may_reduce);
}
void outbox_cache() {
    auto b = std::make_unique<OutboxBook>();
    const auto verify = [&](std::uint64_t contradictions = 0) {
        std::array<std::uint64_t, 7> counts{};
        for (std::uint64_t id = 1; id < b->next_id(); ++id) {
            const auto* a = b->find(id);
            CHECK(a);
            ++counts[static_cast<std::size_t>(a->phase)];
        }
        const OutboxView expected{b->next_id() - 1, counts[0], counts[1], counts[2],     counts[3],
                                  counts[4],        counts[5], counts[6], contradictions};
        CHECK(b->view() == expected);
    };
    DispatchCommand c{};
    c.reference = 1;
    c.order.id = 1;
    c.limit = {100};
    c.maximum_fee_per_asset = {1};
    c.valid_until = {100};
    c.payload_hash = 42;
    DispatchRecord r{DispatchStage::prepare, 1, 12, 1, DispatchKind::order, 1, 42, 3, 4};
    verify();
    CHECK(b->prepare(r, c, Status::ok, {10}, 3, 4) == Status::ok);
    verify();
    r.checked = {11};
    r.outcome = Handoff::not_sent;
    CHECK(b->finish(r, {12}, 1, 3, 4) == Status::ok);
    verify();
    CHECK(b->finish(r, {12}, 1, 3, 4) == Status::duplicate);
    verify();
    r.id = 2;
    CHECK(b->prepare(r, c, Status::ok, {13}, 3, 4) == Status::ok);
    verify();
    b->restart();
    verify();
    Event f{};
    f.kind = EventKind::fill;
    f.sequence = 1;
    f.fill.order_id = 1;
    f.fill.quantity = {1};
    f.fill.price = {100};
    f.fill.fees = {1};
    CHECK(!b->observe(f, Status::ok));
    verify();
    b->settle_closed(1);
    verify();
    f.sequence = 2;
    CHECK(b->observe(f, Status::ok));
    verify(1);
    CHECK(!b->observe(f, Status::duplicate));
    verify(1);
    Event e{};
    e.kind = EventKind::account_reconciliation;
    e.sequence = 3;
    CHECK(!b->observe(e, Status::ok));
    verify();
    b->settle_closed(1);
    verify();
}
void aggregate() {
    Driver d;
    d.seed(true, 10);
    CHECK(d.submit(2, Side::sell, 6, {201}).status == Status::ok);
    CHECK(d.submit(3, Side::sell, 6, {202}).status == Status::ok);
    CHECK(d.core->safety({202}).exposure.minimum.value == -2);
    Event fee{};
    fee.kind = EventKind::cash_posting;
    fee.cash = {1,     8,     0,    {1, 1, 1}, CashKind::debit_interest, {6000 * money_scale},
                {202}, {203}, {203}};
    const auto out = d.event(fee, {203});
    CHECK(out.status == Status::ok && out.safety.drawdown_latched);
    CHECK(out.generated_cancels == 2 && out.unresolved_cancels == 2 &&
          out.account.pending_sell.value == 12);
    CHECK(d.core->cancel(1) && d.core->cancel(2));
    CHECK(!out.permission.may_increase && out.permission.may_reduce);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g = argv[1];
        if (g == "envelope")
            envelope();
        else if (g == "lifecycle")
            lifecycle();
        else if (g == "dependencies")
            dependencies();
        else if (g == "outbox_cache")
            outbox_cache();
        else if (g == "aggregate")
            aggregate();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
