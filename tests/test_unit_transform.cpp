#include "../scenarios/paired_fixture.hpp"
#include <iostream>
#include <limits>
#include <memory>
using namespace research;
using namespace research::qualification;
namespace {
unsigned checks{};
void check(bool b, const char* e, int l) {
    ++checks;
    if (!b)
        throw std::runtime_error(std::string(e) + " line " + std::to_string(l));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
void rational() {
    CHECK(exact_scale(-8, {1, 4}).value == -2);
    CHECK(exact_scale(INT64_MIN, {1, 1}).value == INT64_MIN);
    CHECK(exact_scale(INT64_MAX, {2, 1}).status == Status::overflow);
    CHECK(exact_scale(1, {1, 2}).status == Status::unsupported);
    CHECK(!exact_scale(1, {0, 1}));
    CHECK(!exact_scale(1, {1, 0}));
    const auto cfg = paired_config(false);
    for (const Rational a : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
        for (const Rational b : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
            for (const auto ticks : {1U, 2U})
                for (const auto lots : {1U, 2U}) {
                    const UnitTransform scale{a, b, ticks, lots};
                    const auto out = rescale_source_config(cfg, scale, 101);
                    CHECK(out);
                    CHECK(out.value.account.quantity_step.value *
                              static_cast<std::int64_t>(b.denominator) ==
                          4 * static_cast<std::int64_t>(b.numerator));
                    CHECK(out.value.native.units.experiment == 101);
                    const auto bytes = encode_source_config(out.value);
                    CHECK(bytes);
                    const auto back = decode_source_config(bytes.value.view());
                    CHECK(back &&
                          back.value.account.quantity_step == out.value.account.quantity_step);
                }
    auto bad = cfg;
    bad.account.fee_per_asset = {1000};
    CHECK(rescale_source_config(bad, {{1, 4}, {4, 1}}, 101).status == Status::unsupported);
    bad = cfg;
    bad.account.quantity_step = {1};
    CHECK(rescale_source_config(bad, {{1, 1}, {1, 4}}, 101).status == Status::unsupported);
    bad = cfg;
    bad.account.target.risk_aversion = 1e-200;
    bad.account.forecast.variance = 1e-200;
    CHECK(rescale_source_config(bad, {}, 101).status == Status::overflow);
    bad = cfg;
    bad.account.forecast.variance = std::numeric_limits<double>::quiet_NaN();
    CHECK(!rescale_source_config(bad, {}, 101));
}
void lattice() {
    for (std::int64_t step = 1; step <= 8; ++step)
        for (std::int64_t limit = 0; limit <= 12; ++limit)
            for (std::int64_t current = -9; current <= 9; ++current)
                for (double mean : {-.25, 0., .25})
                    for (double variance : {0., .125})
                        for (double cost : {0., .03}) {
                            Forecast f{};
                            f.mean_change = mean;
                            f.variance = variance;
                            f.ambiguity = .01;
                            TargetConfig c{cost, 2, {limit}};
                            const auto chosen = robust_target({current}, f, c, {step});
                            bool found = false;
                            std::int64_t best{};
                            double score{};
                            for (std::int64_t q = -limit; q <= limit; ++q) {
                                if ((q - current) % step != 0)
                                    continue;
                                const auto value = target_objective({q}, {current}, f, c);
                                if (!found || value > score ||
                                    (value == score &&
                                     (std::abs(q - current) < std::abs(best - current) ||
                                      (std::abs(q - current) == std::abs(best - current) &&
                                       std::abs(q) < std::abs(best))))) {
                                    found = true;
                                    best = q;
                                    score = value;
                                }
                            }
                            CHECK(found ? chosen && chosen.value.value == best
                                        : chosen.status == Status::infeasible);
                        }
    CHECK(!robust_target({0}, {}, TargetConfig{}, {0}));
    auto c = paired_config(false).account;
    auto core = std::make_unique<SessionEngine>(c);
    Event e{};
    e.sequence = 1;
    e.available = {100};
    e.kind = EventKind::observation;
    e.observation = {{{1, 1, 1}, 1, {100}, {100}, Quality::valid, true},
                     {99'980'000},
                     {100'020'000},
                     {1024},
                     {96}};
    CHECK(core->apply(e).decision.target.value == 28);
    e = {};
    e.sequence = 2;
    e.available = {101};
    e.kind = EventKind::submit;
    e.order = {1, 1, {1, 1, 1}, research::Side::buy, {3}, {101}};
    CHECK(core->apply(e).status == Status::invalid);
    c.native_control.required = false;
    core = std::make_unique<SessionEngine>(c);
    e = {};
    e.sequence = 1;
    e.available = {100};
    e.kind = EventKind::observation;
    e.observation = {{{1, 1, 1}, 1, {100}, {100}, Quality::valid, true},
                     {99'980'000},
                     {100'020'000},
                     {1024},
                     {96}};
    CHECK(core->apply(e).suggested_delta.value == 12);
    e = {};
    e.sequence = 2;
    e.available = {101};
    e.kind = EventKind::submit;
    e.order = {1, 1, {1, 1, 1}, research::Side::buy, {12}, {101}};
    CHECK(core->apply(e).status == Status::ok);
    e = {};
    e.sequence = 3;
    e.available = {103};
    e.kind = EventKind::fill;
    e.fill = {1, 1, {1, 1, 1}, {1}, {100'020'000}, {1600}, {102}, {103}};
    CHECK(core->apply(e).account.position.value == 1);
    e = {};
    e.sequence = 4;
    e.available = {104};
    e.kind = EventKind::observation;
    e.observation = {
        {{1, 1, 1}, 2, {104}, {104}, Quality::valid, true}, {99'980'000}, {100'020'000}, {1}, {1}};
    const auto infeasible = core->apply(e);
    CHECK(infeasible.status == Status::infeasible && infeasible.generated_cancels == 1 &&
          infeasible.account.pending_buy.value == 11); // truth is booked even below order quantum
}
void risk() {
    for (const auto a : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}})
        for (const auto b : {Rational{1, 4}, Rational{1, 1}, Rational{4, 1}}) {
            auto reference = paired_config(false);
            reference.account.native_control.required = false;
            reference.account.drawdown_limit = {300000};
            const UnitTransform scale{a, b};
            const auto cfg = rescale_source_config(reference, scale, 201);
            CHECK(cfg);
            auto core = std::make_unique<SessionEngine>(cfg.value.account);
            Event e{};
            e.sequence = 1;
            e.kind = EventKind::observation;
            e.available = {100};
            e.observation = {{{1, 1, 1}, 1, {100}, {100}, Quality::valid, true},
                             {99'980'000},
                             {100'020'000},
                             {1024},
                             {96}};
            auto transformed = rescale_event(e, scale);
            CHECK(transformed && core->apply(transformed.value).status == Status::ok);
            e = {};
            e.sequence = 2;
            e.kind = EventKind::submit;
            e.available = {101};
            e.order = {1, 1, {1, 1, 1}, research::Side::buy, {12}, {101}};
            transformed = rescale_event(e, scale);
            CHECK(transformed && core->apply(transformed.value).status == Status::ok);
            e = {};
            e.sequence = 3;
            e.kind = EventKind::fill;
            e.available = {103};
            e.fill = {1, 1, {1, 1, 1}, {12}, {100'020'000}, {19200}, {102}, {103}};
            transformed = rescale_event(e, scale);
            CHECK(transformed);
            const auto out = core->apply(transformed.value);
            CHECK(out.status == Status::ok && !out.permission.may_increase &&
                  out.permission.may_reduce);
            CHECK(exact_scale(out.suggested_delta.value, {b.denominator, b.numerator}).value ==
                  -12);
            CHECK(exact_scale(out.equity.value, {a.denominator, a.numerator}).value ==
                  99'999'500'800);
            CHECK(exact_scale(out.account.fees.value, {a.denominator, a.numerator}).value == 19200);
        }
}
void events() {
    UnitTransform t{{4, 1}, {1, 4}};
    for (std::uint16_t k = 1; k <= 21; ++k) {
        Event e{};
        e.kind = static_cast<EventKind>(k);
        e.fill = {1, 2, {1, 1, 1}, {4}, {100'000'000}, {-1600}, {100}, {101}};
        e.order.quantity = {4};
        e.observation.bid = {99'980'000};
        e.observation.ask = {100'020'000};
        e.observation.bid_size = {1024};
        e.observation.ask_size = {96};
        e.correction.quantity = {4};
        e.correction.price = {100'000'000};
        e.correction.fees = {1600};
        e.parent.quantity = {36};
        e.borrow.max_short = {40};
        e.native.maximum_delta = {4};
        e.closure.expected_filled = {4};
        e.reconciliation.position = {4};
        e.cash.amount = {1234};
        const auto out = rescale_event(e, t);
        CHECK(out);
        const auto back = rescale_event(out.value, {{1, 4}, {4, 1}});
        CHECK(back && back.value == e);
    }
    Event tiny{};
    tiny.kind = EventKind::fill;
    tiny.fill.quantity = {1};
    CHECK(rescale_event(tiny, {{1, 1}, {1, 4}}).status == Status::unsupported);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string g(argv[1]);
        if (g == "rational")
            rational();
        else if (g == "lattice")
            lattice();
        else if (g == "risk")
            risk();
        else if (g == "events")
            events();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
