#include "research/native_actor.hpp"
#include <iostream>
using namespace research;
namespace na = research::native_actor;
namespace ns = research::native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
struct Trace {
    Time previous{};
    bool good{true};
    std::uint64_t records{}, trades{};
    na::Actor* actor{};
    bool reentry_ok{true};
    static void observe(void* p, const na::Record& r) noexcept {
        auto& t = *static_cast<Trace*>(p);
        ++t.records;
        t.good = t.good && r.at.value >= t.previous.value;
        t.previous = r.at;
        if (r.kind == na::Kind::submit)
            t.good = t.good && r.quantity.value > 0 && r.quantity.value <= 4;
        if (r.kind == na::Kind::settlement) {
            ++t.trades;
            t.good = t.good && r.fee.value == r.quantity.value * 1000;
        }
        if (t.actor && r.kind == na::Kind::market)
            t.reentry_ok = t.reentry_ok && t.actor->step(r.quote) == Status::wrong_state;
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        std::string g = argv[1];
        if (g == "config") {
            CHECK(na::valid({}));
            for (unsigned k = 0; k < 3; ++k) {
                na::Config c{};
                if (k == 0)
                    c.limit = {3};
                if (k == 1)
                    c.epoch = {0};
                if (k == 2)
                    c.policy = static_cast<na::Policy>(2);
                CHECK(!na::valid(c));
                bool rejected = false;
                try {
                    na::Actor a(c);
                } catch (const std::invalid_argument&) {
                    rejected = true;
                }
                CHECK(rejected);
            }
        } else if (g == "cash" || g == "tracking" || g == "pending") {
            Trace trace;
            na::Config config{};
            config.policy = g == "cash" ? na::Policy::cash : na::Policy::tracking;
            na::Actor actor(config, Trace::observe, &trace);
            ns::Generator generator({ns::Family::persistent, 0, config.epoch});
            for (unsigned n = 0; n < ns::total; ++n) {
                auto q = generator.next().value;
                CHECK(actor.step(q) == Status::ok);
                if (g == "pending" && actor.view().submits) {
                    auto before = actor.view();
                    CHECK(before.pending_buy.value + before.pending_sell.value > 0);
                    auto final = actor.finish();
                    CHECK(final.censored && final.submits == before.submits &&
                          final.settlements == 0);
                    CHECK(final.pending_buy == before.pending_buy &&
                          final.pending_sell == before.pending_sell);
                    CHECK(actor.step(generator.next().value) == Status::wrong_state);
                    std::cout << g << " passed\n";
                    return 0;
                }
            }
            CHECK(trace.good);
            auto before = actor.view();
            auto final = actor.finish();
            CHECK(final.fault == Status::ok && final.quotes == ns::total &&
                  final.position == before.position && final.cash == before.cash);
            CHECK(!final.pending_buy.value && !final.pending_sell.value);
            if (g == "cash")
                CHECK(!final.censored && !final.submits && !final.fees.value &&
                      !final.position.value && final.cash.value == 100000000000);
            else {
                CHECK(final.submits > 1 && final.settlements == final.submits &&
                      trace.trades == final.settlements && final.cancel_requests > 0);
                CHECK(final.censored == (final.position.value != 0));
            }
        } else {
            Trace trace;
            na::Actor a({}, Trace::observe, &trace);
            ns::Generator generator(ns::PublicId{});
            if (g == "boot")
                CHECK(a.view().source_inputs == 4 && a.view().quotes == 0 &&
                      a.engine().now().value == 1000000204);
            else if (g == "profile") {
                auto c = native_protocol::profile();
                c.account.target.limit = {4};
                auto x = encode_source_config(c), y = encode_source_config(a.source_config());
                CHECK(x && y && x.value.size == y.value.size &&
                      std::equal(x.value.view().begin(), x.value.view().end(),
                                 y.value.view().begin()));
            } else if (g == "warmup" || g == "clocks" || g == "incomplete" || g == "replay" ||
                       g == "reentry") {
                std::unique_ptr<na::Actor> b;
                if (g == "replay")
                    b = std::make_unique<na::Actor>();
                if (g == "reentry")
                    trace.actor = &a;
                for (unsigned n = 0; n < 64; ++n) {
                    auto q = generator.next().value;
                    CHECK(a.step(q) == Status::ok);
                    if (b)
                        CHECK(b->step(q) == Status::ok &&
                              b->engine().digest() == a.engine().digest());
                }
                CHECK(trace.good && trace.reentry_ok && !a.view().submits &&
                      a.view().model_unavailable == 32 && a.engine().risk_state().model_available);
                if (g == "incomplete") {
                    CHECK(a.step(generator.next().value, false) == Status::unavailable);
                    CHECK(!a.engine().risk_state().model_available);
                    auto v = a.view();
                    CHECK(a.step(generator.next().value) == Status::unavailable &&
                          a.view().source_inputs == v.source_inputs);
                }
            } else {
                auto q = generator.next().value;
                if (g == "gap") {
                    q = generator.next().value;
                    CHECK(a.step(q) == Status::gap && !a.view().quotes);
                } else if (g == "invalid") {
                    q.bid = 0;
                    CHECK(a.step(q) == Status::invalid && !a.view().quotes);
                } else {
                    CHECK(a.step(q) == Status::ok);
                    auto before = a.view();
                    if (g == "duplicate")
                        CHECK(a.step(q) == Status::duplicate &&
                              a.view().source_inputs == before.source_inputs &&
                              a.engine().digest() == before.digest);
                    else if (g == "conflict") {
                        q.bid--;
                        CHECK(a.step(q) == Status::conflict &&
                              a.view().source_inputs == before.source_inputs);
                    } else if (g == "finish") {
                        auto final = a.finish();
                        CHECK(final.finished && final.censored && final.digest == before.digest &&
                              a.finish().digest == final.digest);
                        CHECK(a.step(generator.next().value) == Status::wrong_state);
                    } else
                        return 2;
                }
            }
        }
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
