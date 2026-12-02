#include "../scenarios/evaluator_fixture.hpp"
#include <cmath>
#include <iostream>
#include <limits>
using namespace research;
using namespace research::qualification;
namespace ne = native_evaluator;
namespace na = native_actor;
namespace ns = native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
ne::Config config() {
    return {{1, 1, 1}, {100}, {110}, {120}, {2}, {100}, 1, ne::Endpoint::scheduled};
}
ne::Sample sample(bool before, std::uint64_t seq, Time at, Account a, Price bid = {100},
                  Price ask = {102}) {
    ne::Sample s{};
    s.before = before;
    s.at = at;
    s.assessment_end = {UINT64_MAX};
    s.event_sequence = seq;
    s.account_sequence = before ? seq - 1 : seq;
    s.kind = seq == 1 ? EventKind::observation : EventKind::timer;
    s.observation_accepted = !before && seq == 1;
    s.account = a;
    s.quote_known = true;
    s.quote = {{{1, 1, 1}, 1, {99}, {99}, Quality::valid, true}, bid, ask, {100}, {100}};
    s.increase = s.reduce = true;
    return s;
}
void pair(ne::Evaluator& e, std::uint64_t seq, Time at, Account a, Price bid = {100},
          Price ask = {102}) {
    CHECK(e.observe(sample(true, seq, at, a, bid, ask)) == Status::ok);
    CHECK(e.observe(sample(false, seq, at, a, bid, ask)) == Status::ok);
}
na::View finished() {
    na::View v{};
    v.finished = true;
    return v;
}
struct Trace {
    std::uint64_t pre{}, post{};
    bool good{true};
    static void see(void* ptr, const ne::Sample& s, const ne::Point& p) noexcept {
        auto& t = *static_cast<Trace*>(ptr);
        if (s.before)
            ++t.pre;
        else
            ++t.post;
        t.good = t.good &&
                 s.event_sequence == (s.before ? s.account_sequence + 1 : s.account_sequence) &&
                 p.at == s.at;
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g = argv[1];
        auto c = config();
        Account a{};
        a.cash = {1000};
        if (g == "config") {
            CHECK(ne::valid(c));
            for (unsigned n = 0; n < 7; ++n) {
                auto bad = c;
                if (n == 0)
                    bad.begin = {0};
                if (n == 1)
                    bad.score_end = bad.begin;
                if (n == 2)
                    bad.end = bad.score_end;
                if (n == 3)
                    bad.exit_fee = {-1};
                if (n == 4)
                    bad.expected_quotes = 0;
                if (n == 5)
                    bad.identity = {};
                if (n == 6)
                    bad.quote_age = {0};
                CHECK(!ne::valid(bad) && !ne::encode(bad));
            }
        } else if (g == "codec") {
            auto x = ne::encode(c);
            CHECK(x && ne::decode(x.value.bytes).value == c);
            for (std::size_t k = 0; k < 69; ++k)
                CHECK(!ne::decode(std::span(x.value.bytes).first(k)));
            auto bad = x.value;
            bad.bytes[68] = std::byte{2};
            CHECK(!ne::decode(bad.bytes));
            bad = x.value;
            bad.bytes[0] = std::byte{2};
            CHECK(!ne::decode(bad.bytes));
        } else if (g == "money" || g == "reserve") {
            ne::Evaluator e(c);
            a.position = {2};
            a.fees = {17};
            pair(e, 1, {100}, a);
            CHECK(e.point().equity.value == 1196 && e.point().posted_equity.value == 1200 &&
                  e.point().exit_reserve.value == 4);
            a.position = {-2};
            pair(e, 2, {110}, a);
            CHECK(e.point().equity.value == 792);
        } else if (g == "funding") {
            ne::Evaluator e(c);
            auto before = sample(true, 1, {100}, a);
            before.funding.unposted = {Money{3}, Money{5}, Money{7}};
            CHECK(e.observe(before) == Status::ok && e.point().equity.value == 995);
            auto after = sample(false, 1, {100}, a);
            after.account.cash = {1005};
            after.funding.unposted = {Money{3}, Money{0}, Money{7}};
            CHECK(e.observe(after) == Status::ok && e.point().equity.value == 995);
        } else if (g == "mark") {
            ne::Evaluator e(c);
            a.position = {1};
            pair(e, 1, {100}, a);
            pair(e, 2, {110}, a, {90}, {92});
            a.cash = {1088};
            a.position = {0};
            pair(e, 3, {120}, a, {90}, {92});
            auto s = e.finish(finished());
            CHECK(s.return_defined && s.initial_equity.value == 1098 &&
                  s.final_equity.value == 1088 && s.max_drawdown.value == 10 &&
                  std::abs(s.max_relative_drawdown - 10. / 1098) < 1e-15 && s.pnl.value == -10);
        } else if (g == "stale") {
            c.quote_age = {5};
            ne::Evaluator e(c);
            pair(e, 1, {100}, a);
            pair(e, 2, {120}, a);
            auto s = e.finish(finished());
            CHECK(s.censored && !s.return_defined && s.observed.value == 20 && s.fresh.value == 5 &&
                  e.point().status == Status::stale);
            auto good = config();
            ne::Evaluator identity(good);
            pair(identity, 1, {100}, a);
            auto wrong = sample(true, 2, {110}, a);
            wrong.quote.stamp.identity = {2, 1, 1};
            CHECK(identity.observe(wrong) == Status::ok);
            wrong = sample(false, 2, {110}, a);
            wrong.quote.stamp.identity = {2, 1, 1};
            CHECK(identity.observe(wrong) == Status::ok);
            pair(identity, 3, {110}, a);
            pair(identity, 4, {120}, a);
            const auto missing = identity.finish(finished());
            CHECK(missing.censored && missing.fresh == missing.observed);

        } else if (g == "sequence") {
            ne::Evaluator e(c);
            CHECK(e.observe(sample(false, 1, {100}, a)) == Status::gap);
            CHECK(e.observe(sample(true, 1, {100}, a)) == Status::gap);
        } else if (g == "clock") {
            ne::Evaluator e(c);
            pair(e, 1, {100}, a);
            CHECK(e.observe(sample(true, 2, {99}, a)) == Status::invalid);
        } else if (g == "area" || g == "commitment") {
            ne::Evaluator e(c);
            a.position = {2};
            a.pending_buy = {3};
            pair(e, 1, {100}, a);
            pair(e, 2, {110}, a);
            pair(e, 3, {120}, a);
            auto v = finished();
            v.censored = true;
            auto s = e.finish(v);
            CHECK(s.asset_time.lo == 40 && s.committed_time.lo == 100 &&
                  s.score_asset_time.lo == 20 && s.notional_time.lo == 4080 &&
                  s.score_notional_time.lo == 2040 && s.exposure_defined &&
                  s.average_score_inventory == 2 && s.censored && !s.return_defined);
        } else if (g == "boundary") {
            ne::Evaluator e(c);
            auto x = sample(true, 1, {100}, a);
            x.assessment_end = {105};
            CHECK(e.observe(x) == Status::ok);
            x = sample(false, 1, {100}, a);
            x.assessment_end = {105};
            CHECK(e.observe(x) == Status::ok);
            pair(e, 2, {120}, a);
            auto s = e.finish(finished());
            CHECK(s.assessed.value == 5 && s.increase.value == 5 && s.reduce.value == 5 &&
                  s.observed.value == 20);
        } else if (g == "overflow") {
            ne::Evaluator e(c);
            a.cash = {INT64_MAX};
            a.position = {1};
            CHECK(e.observe(sample(true, 1, {100}, a)) == Status::overflow &&
                  e.finish(finished()).hard_fault);
        } else if (g == "pending" || g == "censor") {
            ne::Evaluator e(c);
            pair(e, 1, {100}, a);
            a.pending_buy = {1};
            pair(e, 2, {120}, a);
            auto s = e.finish(finished());
            CHECK(s.censored && !s.return_defined && s.pending_buy.value == 1 && s.final_defined);
        } else if (g == "insolvency") {
            ne::Evaluator e(c);
            pair(e, 1, {100}, a);
            a.cash = {0};
            pair(e, 2, {120}, a);
            auto s = e.finish(finished());
            CHECK(s.hard_fault && !s.return_defined);
        } else if (g == "moments" || g == "cohort" || g == "rejected") {
            ne::Cohort pool;
            ne::Summary s{};
            s.finished = s.return_defined = true;
            s.simple_return = .01;
            s.max_relative_drawdown = .02;
            CHECK(pool.add(1, s) == Status::ok && !pool.statistics().defined);
            s.simple_return = .03;
            CHECK(pool.add(2, s) == Status::ok);
            auto stats = pool.statistics();
            CHECK(stats.defined && std::abs(stats.mean - .02) < 1e-15 &&
                  std::abs(stats.sample_sd - std::sqrt(.0002)) < 1e-15 &&
                  std::abs(stats.sharpe - std::sqrt(2.)) < 1e-12);
            CHECK(pool.add(2, s) == Status::conflict && pool.statistics().cases == 2);
            s.censored = true;
            s.return_defined = false;
            CHECK(pool.add(3, s) == Status::unavailable && !pool.statistics().defined &&
                  pool.statistics().cases == 3 && pool.statistics().eligible == 2);
            ne::Cohort zero;
            s.censored = false;
            s.return_defined = true;
            s.simple_return = .1;
            CHECK(zero.add(1, s) == Status::ok && zero.add(2, s) == Status::ok &&
                  !zero.statistics().defined);
            s.simple_return = std::numeric_limits<double>::quiet_NaN();
            CHECK(zero.add(3, s) == Status::invalid);
        } else if (g == "observer") {
            Trace t;
            ne::Runner owner(evaluated_config(), ne::Endpoint::scheduled, Trace::see, &t);
            CloseoutQuotes quotes(ExitCase::short_position);
            for (unsigned n = 0; n < 64; ++n)
                CHECK(owner.step(quotes.next()) == Status::ok);
            auto result = owner.finish();
            CHECK(t.good && t.pre == t.post && t.post == result.events && result.censored &&
                  !result.return_defined);
        } else if (g == "terminal" || g == "observed" || g == "partial" || g == "fault" ||
                   g == "cash" || g == "short" || g == "blocked") {
            const unsigned which = g == "cash" ? 0 : g == "blocked" ? 2 : 1;
            Trace trace;
            ne::Runner owner(evaluated_config(which),
                             g == "observed" ? ne::Endpoint::observed : ne::Endpoint::scheduled,
                             Trace::see, &trace);
            CloseoutQuotes quotes(evaluated_case(which));
            const auto count = (g == "partial" || g == "fault") ? ns::warmup + 1001 : ns::total;
            for (unsigned n = 0; n < count; ++n)
                CHECK(owner.step(quotes.next()) == Status::ok);
            if (g == "fault") {
                auto bad = quotes.next();
                bad.bid = 0;
                CHECK(owner.step(bad) == Status::invalid);
            }
            const auto s = owner.finish();
            CHECK(s.status == Status::ok && trace.good && trace.pre == trace.post &&
                  s.events == trace.post && owner.finish().events == s.events);
            if (g == "partial" || g == "fault" || g == "observed" || g == "blocked") {
                CHECK(s.censored && !s.return_defined);
                if (g == "fault")
                    CHECK(s.hard_fault);
                if (g == "blocked")
                    CHECK(s.position.value == 8 && s.exit_reserve.value == 8000 &&
                          s.observed.value == 15000000000ULL);
                if (g == "observed")
                    CHECK(s.observed.value == 14999000016ULL);
            } else
                CHECK(s.return_defined && !s.censored && !s.hard_fault &&
                      s.initial_equity.value == 100000000000 && s.final_equity == s.cash &&
                      s.observed.value == 15000000000ULL && s.fresh == s.observed &&
                      s.exposure_defined && s.assessed == s.observed);
            CHECK(s.increase.value <= s.assessed.value && s.reduce.value <= s.assessed.value);
            if (g == "cash")
                CHECK(s.pnl.value == 951 && !s.asset_time.lo && !s.max_drawdown.value);
        } else
            return 2;
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
