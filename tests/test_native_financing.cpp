#include "../scenarios/financing_fixture.hpp"
#include <iostream>
using namespace research;
using namespace research::qualification;
namespace nf = native_financing;
namespace na = native_actor;
namespace ns = native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
const Identity id{1, 1, 1};
nf::Config config() {
    return {true, {10}, {2}, 1000000000, 1000000000, 1000000000};
}
void pay(nf::Producer& p, Time at) {
    CHECK(p.prepare(at) == Status::ok);
    unsigned n{};
    while (const auto cash = p.next()) {
        CHECK(cash.value.id == p.state().postings + 1);
        CHECK(p.accept(cash.value) == Status::ok);
        ++n;
    }
    CHECK(n == 3 && !p.state().pending);
}
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g = argv[1];
        auto c = config();
        nf::Producer p(c, id, 8, {100}, {110});
        Account a{};
        a.cash = {5};
        if (g == "config") {
            CHECK(nf::valid(c));
            for (unsigned k = 0; k < 5; ++k) {
                auto bad = c;
                if (k == 0)
                    bad.enabled = false;
                if (k == 1)
                    bad.year = {0};
                if (k == 2)
                    bad.interval = {0};
                if (k == 3)
                    bad.debit_ppb = 1000000001;
                if (k == 4)
                    bad.interval = {11};
                CHECK(!nf::valid(bad) && !nf::encode(bad));
            }
            CHECK(nf::valid({}));
        } else if (g == "codec") {
            auto wire = nf::encode(c);
            CHECK(wire && nf::decode(wire.value.bytes).value == c);
            for (std::size_t k = 0; k < 33; ++k)
                CHECK(!nf::decode(std::span(wire.value.bytes).first(k)));
            auto bad = wire.value;
            bad.bytes[4] = std::byte{2};
            CHECK(!nf::decode(bad.bytes));
            bad = wire.value;
            bad.bytes[0] = std::byte{2};
            CHECK(!nf::decode(bad.bytes));
            std::array<std::byte, 34> extra{};
            CHECK(!nf::decode(extra));
            CHECK(nf::decode(nf::encode({}).value.bytes).value == nf::Config{});
        } else if (g == "binding") {
            CHECK(!nf::valid_binding(c, {}, 8, {100}, {110}) &&
                  !nf::valid_binding(c, id, 0, {100}, {110}) &&
                  !nf::valid_binding(c, id, 8, {100}, {111}));
            auto b = c;
            b.year = {10000};
            b.interval = {1};
            CHECK(!nf::valid_binding(b, id, 8, {100}, {3100}) &&
                  nf::valid_binding(b, id, 8, {100}, {2830}));
            auto actor = financed_actor_config();
            actor.financing.interval = {1000001};
            CHECK(!na::valid(actor));
            actor = financed_actor_config();
            actor.financing.year = {10};
            CHECK(!na::valid(actor));
        } else if (g == "exact") {
            a.cash = {-100};
            a.position = {-2};
            CHECK(p.advance({110}, a, {10}) == Status::ok);
            CHECK(p.state().rounded == std::array<Money, 3>{Money{100}, Money{0}, Money{20}});
            pay(p, {110});
            CHECK(p.state().posted == p.state().rounded &&
                  p.state().unposted == std::array<Money, 3>{});
        } else if (g == "debt" || g == "borrow") {
            a.cash = g == "debt" ? Money{-100} : Money{0};
            a.position = g == "borrow" ? Quantity{-2} : Quantity{};
            CHECK(p.advance({104}, a, {10}) == Status::ok &&
                  p.advance({110}, a, {10}) == Status::ok);
            CHECK(p.state().rounded[0].value == (g == "debt" ? 100 : 0) &&
                  p.state().rounded[1].value == 0 &&
                  p.state().rounded[2].value == (g == "borrow" ? 20 : 0));
        } else if (g == "replay") {
            PipelineConfig account{};
            account.initial_cash = {5};
            account.accounting = {7, 8, 9};
            auto first = std::make_unique<SessionEngine>(account);
            auto replay = std::make_unique<SessionEngine>(account);
            CHECK(first->valid_config() && replay->valid_config());
            std::array<Event, 15> history{};
            std::size_t n{};
            for (std::uint64_t at = 102; at <= 110; at += 2) {
                CHECK(p.advance({at}, first->account(), {}) == Status::ok &&
                      p.prepare({at}) == Status::ok);
                while (const auto posting = p.next()) {
                    Event event{};
                    event.kind = EventKind::cash_posting;
                    event.sequence = n + 1;
                    event.available = {at};
                    event.cash = posting.value;
                    const auto wire = encode_event(event);
                    CHECK(wire);
                    const auto decoded = decode_event(wire.value.view());
                    CHECK(decoded);
                    history[n++] = decoded.value;
                    const auto out = first->apply(decoded.value);
                    CHECK(out.consumed && out.status == Status::ok &&
                          p.accept(posting.value) == Status::ok);
                }
            }
            for (const auto& event : history)
                CHECK(replay->apply(event).status == Status::ok);
            CHECK(n == 15 && first->digest() == replay->digest() &&
                  first->account().cash.value > 5 &&
                  first->account().financing.value == -p.state().posted[1].value &&
                  first->account().cash_posting_count == 15);
        } else if (g == "rounding") {
            for (std::int64_t principal = 0; principal < 50; ++principal)
                for (unsigned n = 0; n <= 10; ++n) {
                    nf::Producer x(c, id, 8, {100}, {110});
                    a.cash = {principal};
                    CHECK(x.advance({100 + n}, a, {}) == Status::ok);
                    const auto numerator = principal * n;
                    auto q = numerator / 10;
                    auto rem = numerator % 10;
                    if (rem > 5 || (rem == 5 && (q & 1)))
                        ++q;
                    CHECK(x.state().rounded[1].value == q);
                }
        } else if (g == "partition") {
            nf::Producer q(c, id, 8, {100}, {110});
            a.cash = {7};
            a.position = {-3};
            for (unsigned n = 1; n <= 10; ++n)
                CHECK(p.advance({100 + n}, a, {11}) == Status::ok);
            CHECK(q.advance({110}, a, {11}) == Status::ok && p.state() == q.state());
            pay(p, {110});
            pay(q, {110});
            CHECK(p.state() == q.state());
        } else if (g == "cash") {
            CHECK(p.advance({110}, a, {}) == Status::ok && p.state().rounded[1].value == 5 &&
                  !p.state().rounded[0].value && !p.state().rounded[2].value);
        } else if (g == "mark") {
            a.cash = {0};
            a.position = {-2};
            CHECK(p.advance({105}, a, {10}) == Status::ok &&
                  p.advance({110}, a, {20}) == Status::ok && p.state().rounded[2].value == 30);
        } else if (g == "overflow") {
            const auto before = p.state();
            a.cash = {INT64_MIN};
            CHECK(p.advance({105}, a, {10}) == Status::overflow && p.state() == before);
            a.cash = {0};
            a.position = {-2};
            CHECK(p.advance({105}, a, {INT64_MAX}) == Status::overflow && p.state() == before);
            CHECK(p.advance({105}, a, {}) == Status::unavailable && p.state() == before);
            a.position = {INT64_MIN};
            CHECK(p.advance({105}, a, {1}) == Status::overflow && p.state() == before);
        } else if (g == "clock") {
            CHECK(p.advance({99}, a, {}) == Status::ok && p.advance({105}, a, {}) == Status::ok);
            auto before = p.state();
            CHECK(p.advance({104}, a, {}) == Status::future &&
                  p.advance({111}, a, {}) == Status::invalid && p.state() == before &&
                  p.prepare({106}) == Status::invalid);
        } else if (g == "pending" || g == "acknowledgement") {
            CHECK(p.advance({102}, a, {}) == Status::ok && p.prepare({102}) == Status::ok);
            const auto s = p.state();
            auto next = p.next().value;
            next.amount.value++;
            CHECK(p.accept(next) == Status::conflict && p.state() == s &&
                  p.advance({103}, a, {}) == Status::wrong_state &&
                  p.prepare({102}) == Status::wrong_state);
            CHECK(p.accept(p.next().value) == Status::ok && p.state().postings == 1 &&
                  p.state().pending);
            CHECK(p.accept(p.next().value) == Status::ok && p.state().posted[1].value == 1);
            CHECK(p.accept(p.next().value) == Status::ok && !p.state().pending &&
                  p.state().periods == 1 && p.state().next_due.value == 104 && !p.next());
            CHECK(p.accept(next) == Status::wrong_state);
        } else if (g == "zero_rates") {
            c.debit_ppb = c.credit_ppb = c.borrow_ppb = 0;
            nf::Producer q(c, id, 8, {100}, {110});
            CHECK(q.advance({110}, a, {}) == Status::ok);
            pay(q, {110});
            CHECK(q.state().posted == std::array<Money, 3>{} && q.state().postings == 3);
        } else if (g == "disabled") {
            nf::Producer q({}, id, 8, {100}, {110});
            CHECK(q.advance({UINT64_MAX}, a, {}) == Status::ok && q.state() == nf::State{} &&
                  !q.next());
            na::Config one{}, two{};
            two.financing = {};
            na::Actor x(one), y(two);
            ns::Generator quotes(ns::PublicId{});
            for (unsigned n = 0; n < 64; ++n) {
                auto quote = quotes.next().value;
                CHECK(x.step(quote) == Status::ok && y.step(quote) == Status::ok &&
                      x.engine().digest() == y.engine().digest());
            }
            CHECK(!x.view().cash_postings);
        } else if (g == "immutable") {
            auto cfg = financed_actor_config();
            const auto wire = encode_source_config(na::source_profile(cfg));
            auto old = cfg;
            old.financing = {};
            CHECK(wire &&
                  wire.value.bytes == encode_source_config(na::source_profile(old)).value.bytes);
            na::Actor owner(cfg);
            cfg.financing.credit_ppb = 0;
            CHECK(owner.financing_config().credit_ppb == 20000000);
        } else if (g == "credit" || g == "short" || g == "partial" || g == "fault") {
            const auto kind = g == "short" ? ExitCase::short_position : ExitCase::long_position;
            auto cfg = financed_actor_config(kind);
            if (g != "short")
                cfg.policy = na::Policy::cash;
            na::Actor owner(cfg);
            CloseoutQuotes quotes(kind);
            const auto count = g == "partial" || g == "fault" ? ns::warmup + 1001 : ns::total;
            for (unsigned n = 0; n < count; ++n)
                CHECK(owner.step(quotes.next()) == Status::ok);
            auto before = owner.view();
            if (g == "fault") {
                auto bad = quotes.next();
                bad.bid = 0;
                CHECK(owner.step(bad) == Status::invalid);
            }
            const auto v = owner.finish();
            CHECK(v.cash_postings > 0 && v.credit_interest.value > 0 &&
                  v.financing.value ==
                      v.debit_interest.value + v.stock_borrow.value - v.credit_interest.value &&
                  owner.finish().digest == v.digest);
            if (g == "fault")
                CHECK(v.censored && v.fault == Status::invalid &&
                      v.cash_postings == before.cash_postings && v.digest == before.digest);
            else {
                CHECK(v.fault == Status::ok && !v.funding.pending &&
                      v.funding.unposted == std::array<Money, 3>{} &&
                      v.funding.posted_through == owner.engine().now());
                if (g == "partial")
                    CHECK(v.censored && v.cash_postings == 6);
                else
                    CHECK(!v.censored && v.cash_postings == 45 && !v.position.value);
            }
            if (g == "short")
                CHECK(v.closeout_entry.value == -8 && v.stock_borrow.value > 0 &&
                      v.liquidation_submits >= 2);
            if (g == "credit")
                CHECK(!v.submits && v.cash.value == 100000000000 + v.credit_interest.value &&
                      !v.stock_borrow.value);
        } else
            return 2;
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
