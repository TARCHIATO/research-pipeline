#include "../scenarios/venue_fixture.hpp"
#include <iostream>
using namespace research;
using namespace research::qualification;
namespace {
std::uint64_t checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
void config() {
    CHECK(nv::valid({}));
    for (unsigned k = 0; k < 7; ++k) {
        nv::Config c{};
        if (k == 0)
            c.latency = {};
        if (k == 1)
            c.tick = {1};
        if (k == 2)
            c.fee_per_asset = {-1};
        if (k == 3)
            c.identity.session = 0;
        if (k == 4)
            c.top_ppm = 1000001;
        if (k == 5)
            c.flow_ppm = 1000001;
        if (k == 6)
            c.bucket_lots = 0;
        CHECK(!nv::valid(c));
    }
}
void warmup() {
    VenueFixture f({}, 0);
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::wrong_state &&
          f.venue->view().credit_micro == 0);
}
void clocks() {
    VenueFixture f;
    auto c = f.command();
    const auto before = f.venue->view();
    CHECK(f.venue->receive(c, {c.order.sent.value - 1}) == Status::future);
    CHECK(f.venue->receive(c, {f.quote.available.value + ns::cadence}) == Status::stale);
    CHECK(f.venue->view() == before);
    auto q = f.quote;
    q.tick += 2;
    q.event.value += 2000000;
    q.available.value += 2000000;
    CHECK(f.venue->publish(q) == Status::gap && f.venue->view() == before);
}
void latency() {
    VenueFixture f;
    auto c = f.command();
    const Time sent{c.order.sent.value + 10};
    CHECK(f.venue->receive(c, sent) == Status::ok);
    CHECK(f.venue->next_due().value.value == sent.value + 100000000);
    CHECK(f.venue->settle({sent.value + 99999999}).status == Status::future);
    auto s = f.resolve();
    CHECK(s.arrival.value == sent.value + 100000000 && s.fill.exchange == s.arrival);
}
void price() {
    VenueFixture f;
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    const auto due = f.venue->next_due().value;
    while (f.quote.available.value + ns::cadence <= due.value)
        f.step(10000, 10002);
    auto s = f.venue->settle(due);
    CHECK(s && s.value.quote_price.value == 100020000 && s.value.fill.price.value == 100020000);
}
void limits() {
    for (auto side : {Side::buy, Side::sell}) {
        VenueFixture f;
        auto c = f.command(1, side);
        c.limit = {side == Side::buy ? 100000000 : 100000000};
        CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
        auto s = f.resolve();
        CHECK(s.filled.value == 0 && s.reason == nv::Reason::limit &&
              s.credit_before == s.credit_after && s.stock_before == s.stock_after);
    }
}
void fees() {
    VenueFixture f;
    auto c = f.command();
    c.maximum_fee_per_asset = {999};
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto s = f.resolve();
    CHECK(s.reason == nv::Reason::fee && !s.filled.value && !s.fill.fees.value);
    VenueFixture g;
    auto d = g.command();
    CHECK(g.venue->receive(d, d.order.sent) == Status::ok);
    auto t = g.resolve();
    CHECK(t.fill.fees.value == t.filled.value * 1000);
}
void stock() {
    nv::Config config{};
    config.latency = {1};
    config.top_ppm = 1000;
    VenueFixture f(config);
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto s = f.resolve();
    CHECK(s.stock_before == 0 && !s.filled.value && s.reason == nv::Reason::no_stock);
}
void flow() {
    nv::Config config{};
    config.latency = {1};
    config.flow_ppm = 0;
    VenueFixture f(config);
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto s = f.resolve();
    CHECK(!s.filled.value && s.reason == nv::Reason::no_flow);
}
void fractional() {
    nv::Config config{};
    config.latency = {1};
    config.flow_ppm = 33333;
    VenueFixture f(config, 1);
    CHECK(f.venue->view().credit_micro == 333330);
    for (unsigned n = 0; n < 3; ++n)
        f.step();
    CHECK(f.venue->view().credit_micro == 1333320);
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto s = f.resolve();
    CHECK(s.filled.value == 1 && s.credit_after == 333320);
}
void shared() {
    VenueFixture f;
    for (unsigned id = 1; id <= 3; ++id) {
        auto c = f.command(id, id == 2 ? Side::sell : Side::buy);
        CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    }
    auto a = f.resolve(), b = f.resolve(), c = f.resolve();
    CHECK(a.filled.value == 4 && b.filled.value == 4 && c.filled.value == 2 &&
          f.venue->view().credit_micro == 0);
}
void duplicate() {
    VenueFixture f;
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto before = f.venue->view();
    CHECK(f.venue->receive(c, c.order.sent) == Status::duplicate && f.venue->view() == before);
    auto s = f.resolve();
    before = f.venue->view();
    CHECK(f.venue->receive(c, c.order.sent) == Status::duplicate && f.venue->view() == before);
    CHECK(f.venue->publish(f.quote) == Status::duplicate && f.venue->view() == before);
    CHECK(*f.venue->result(1) == s);
}
void conflict() {
    VenueFixture f;
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto changed = c;
    changed.limit.value++;
    CHECK(f.venue->receive(changed, c.order.sent) == Status::conflict);
    changed = f.command(2);
    changed.attempt = 1;
    CHECK(f.venue->receive(changed, changed.order.sent) == Status::conflict);
}
void capacity() {
    VenueFixture f;
    for (std::uint64_t id = 1; id <= nv::capacity; ++id) {
        auto c = f.command(id);
        CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    }
    auto c = f.command(nv::capacity + 1);
    CHECK(f.venue->receive(c, c.order.sent) == Status::capacity);
    while (f.venue->next_due())
        (void)f.resolve();
    CHECK(f.venue->view().completed == nv::capacity && f.venue->view().filled_quantity == 10);
    c.order.sent = f.venue->view().clock;
    c.valid_until.value = c.order.sent.value + 100;
    CHECK(f.venue->receive(c, c.order.sent) == Status::capacity);
}
void fifo() {
    VenueFixture f;
    auto a = f.command(40), b = f.command(1);
    CHECK(f.venue->receive(a, a.order.sent) == Status::ok &&
          f.venue->receive(b, b.order.sent) == Status::ok);
    CHECK(f.resolve().order == 40 && f.resolve().order == 1);
}
void tie() {
    nv::Config c{};
    c.latency = {ns::cadence - 1};
    VenueFixture f(c);
    auto command = f.command();
    CHECK(f.venue->receive(command, command.order.sent) == Status::ok);
    const auto due = f.venue->next_due().value;
    CHECK(due.value == f.quote.available.value + ns::cadence);
    CHECK(f.venue->settle(due).status == Status::stale);
    f.step(10000, 10002);
    auto s = f.venue->settle(due);
    CHECK(s && s.value.quote_price.value == 100020000);
}
void skip() {
    nv::Config c{};
    c.latency = {1};
    VenueFixture f(c);
    auto command = f.command();
    CHECK(f.venue->receive(command, command.order.sent) == Status::ok);
    auto next = f.quote;
    next.tick++;
    next.event.value += ns::cadence;
    next.available.value += ns::cadence;
    const auto before = f.venue->view();
    CHECK(f.venue->publish(next) == Status::wrong_state && f.venue->view() == before);
    (void)f.resolve();
    CHECK(f.venue->publish(next) == Status::ok);
}
void partial() {
    nv::Config c{};
    c.latency = {1};
    VenueFixture f(c, 1);
    auto command = f.command();
    CHECK(f.venue->receive(command, command.order.sent) == Status::ok);
    auto s = f.resolve();
    CHECK(s.filled.value == 1 && s.reason == nv::Reason::partial &&
          s.closure.expected_filled.value == 1);
    f.step();
    CHECK(!f.venue->next_due() && f.venue->view().completed == 1);
}
void close() {
    VenueFixture f;
    auto c = f.command();
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto s = f.resolve();
    const auto facts = nv::facts(s, 1);
    CHECK(facts && facts.value.size == 3 && facts.value.events[0].kind == EventKind::accepted &&
          facts.value.events[1].kind == EventKind::fill &&
          facts.value.events[2].kind == EventKind::order_closure);
    CHECK(!nv::facts(s, UINT64_MAX));
}
void replay() {
    VenueFixture a, b;
    for (unsigned k = 0; k < 100; ++k) {
        const auto id = k + 1;
        auto ca = a.command(id), cb = b.command(id);
        CHECK(a.venue->receive(ca, ca.order.sent) == Status::ok &&
              b.venue->receive(cb, cb.order.sent) == Status::ok);
        CHECK(a.resolve() == b.resolve());
        a.step();
        b.step();
    }
    CHECK(a.venue->view() == b.venue->view());
}
void ledger() {
    for (unsigned mode = 0; mode < 3; ++mode) {
        nv::Config c{};
        c.latency = {1};
        VenueFixture f(c, mode == 0 ? 10 : 1);
        auto command = f.command();
        if (mode == 2)
            command.maximum_fee_per_asset = {0};
        auto ledger = std::make_unique<Ledger<>>(c.identity, Money{100000 * money_scale});
        CHECK(ledger->submit(command.order, command.limit, {1000}) == Status::ok);
        CHECK(f.venue->receive(command, command.order.sent) == Status::ok);
        const auto s = f.resolve();
        auto facts = nv::facts(s, 1);
        CHECK(facts);
        for (std::size_t n = 0; n < facts.value.size; ++n) {
            auto e = decode_event(encode_event(facts.value.events[n]).value.view());
            CHECK(e);
            auto status = e.value.kind == EventKind::accepted ? ledger->accept(e.value.reference)
                          : e.value.kind == EventKind::fill   ? ledger->apply(e.value.fill)
                                                              : ledger->close(e.value.closure, 9);
            CHECK(status == Status::ok);
        }
        const auto& account = ledger->account();
        CHECK(!account.pending_buy.value && account.position.value == s.filled.value &&
              account.fees.value == s.fill.fees.value &&
              account.cash.value ==
                  100000 * money_scale - s.filled.value * s.quote_price.value - s.fill.fees.value);
        CHECK(ledger->close(s.closure, 9) == Status::duplicate);
    }
}
void expiry() {
    VenueFixture f;
    auto c = f.command();
    c.valid_until = {c.order.sent.value + 1};
    CHECK(f.venue->receive(c, c.order.sent) == Status::ok);
    auto s = f.resolve();
    CHECK(s.arrival.value > c.valid_until.value && s.filled.value == 4);
}
void native() {
    auto e = native_venue_roundtrip();
    CHECK(e.orders == 1 && e.settled == 1 && e.pending == 0 && e.handed_off && e.closed &&
          e.deadline_before_arrival);
    CHECK(e.fees == e.filled_quantity * 1000 &&
          e.position * e.position == e.filled_quantity * e.filled_quantity);
    CHECK(e.cash == 100000 * money_scale - e.position * e.arrival_price - e.fees);
    std::cout << "native fills=" << e.fills << " position=" << e.position << " cash=" << e.cash
              << " fees=" << e.fees << '\n';
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        std::string g = argv[1];
        if (g == "config")
            config();
        else if (g == "warmup")
            warmup();
        else if (g == "clocks")
            clocks();
        else if (g == "latency")
            latency();
        else if (g == "price")
            price();
        else if (g == "limits")
            limits();
        else if (g == "fees")
            fees();
        else if (g == "stock")
            stock();
        else if (g == "flow")
            flow();
        else if (g == "fractional")
            fractional();
        else if (g == "shared")
            shared();
        else if (g == "duplicate")
            duplicate();
        else if (g == "conflict")
            conflict();
        else if (g == "capacity")
            capacity();
        else if (g == "FIFO")
            fifo();
        else if (g == "tie")
            tie();
        else if (g == "skip")
            skip();
        else if (g == "partial")
            partial();
        else if (g == "close")
            close();
        else if (g == "replay")
            replay();
        else if (g == "ledger")
            ledger();
        else if (g == "native")
            native();
        else if (g == "expiry")
            expiry();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
