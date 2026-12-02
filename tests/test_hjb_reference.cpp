#include "../scenarios/reference_fixture.hpp"
#include "research/informed_hjb.hpp"
#include <cfenv>
#include <iostream>
#include <memory>
#include <stdexcept>
using namespace research;
using namespace research::qualification;
namespace {
unsigned checks{};
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
bool near(double x, double y, double tol = 1e-11) {
    return std::abs(x - y) <= tol * std::max({1., std::abs(x), std::abs(y)});
}
void domain() {
    CHECK(hr::convert({}).status == Status::invalid);
    for (unsigned k : {13U, 14U, 15U, 22U, 23U, 30U, 35U})
        CHECK(hr::convert(reference_fault(k)).status != Status::ok);
    CHECK(hr::convert(reference_fault(31)).status == Status::ok);
    CHECK(hr::convert(reference_fault(32)).status == Status::overflow);
}
void units() {
    for (std::uint64_t h : {1000ULL, 500000ULL, 1'000'000'000ULL, 10'000'000'000ULL}) {
        auto r = reference_request(h, .01);
        auto x = hr::convert(r);
        CHECK(x.status == Status::ok && near(x.drift_begin, .01 * 1e9 / static_cast<double>(h)));
        CHECK(near(x.slice_mean, .01) && x.drift_begin == x.drift_end);
    }
}
void profiles() {
    for (double mean : {-.01, 0., .01})
        for (auto shape : {hr::Shape::constant, hr::Shape::linear_to_zero}) {
            auto r = reference_request(1'000'000'000, mean, shape);
            auto full = hr::convert(r);
            CHECK(full.status == Status::ok && near(full.slice_mean, mean));
            r.plan.start.value += 500000000;
            auto half = hr::convert(r);
            CHECK(near(half.slice_mean, mean * (shape == hr::Shape::constant ? .5 : .25)));
            if (shape == hr::Shape::linear_to_zero)
                CHECK(half.drift_end == 0 && near(half.drift_begin, mean));
        }
}
void provenance_check() {
    for (unsigned k : {3U, 4U, 5U, 6U, 7U, 8U, 9U, 17U, 18U, 24U}) {
        auto x = hr::convert(reference_fault(k));
        CHECK(x.status == Status::incompatible && !x.fallback_eligible);
    }
}
void time() {
    for (unsigned k : {10U, 11U, 12U})
        CHECK(hr::convert(reference_fault(k)).status == Status::future);
    auto r = reference_request();
    r.context.now = r.forecast.valid_until;
    r.plan = {{r.context.now.value}, {r.context.now.value + 1000}};
    CHECK(hr::convert(r).status ==
          Status::stale); // signal window already ended, independent of inclusive TTL
    r = reference_request();
    r.forecast.valid_until = r.forecast.available;
    r.plan = {r.plan.start, r.plan.end};
    CHECK(hr::convert(r).status == Status::ok);
    ++r.context.now.value;
    r.plan.start = r.context.now;
    CHECK(hr::convert(r).status == Status::stale);
    CHECK(hr::convert(reference_fault(25)).status == Status::stale &&
          !hr::convert(reference_fault(25)).fallback_eligible);
    CHECK(hr::convert(reference_fault(36)).fallback_eligible);
}
void window() {
    auto r = reference_request(1'000'000'000, .01, hr::Shape::constant, 1'000'000'000, 250000000);
    --r.plan.start.value;
    CHECK(hr::convert(r).cause == hr::Cause::window);
    CHECK(hr::convert(reference_fault(21)).status == Status::incompatible);
    CHECK(hr::convert(reference_fault(16)).cause == hr::Cause::irregular_labels);
    CHECK(hr::convert(reference_fault(34)).status == Status::stale);
}
void epoch() {
    for (auto shape : {hr::Shape::constant, hr::Shape::linear_to_zero}) {
        auto a = reference_request(1000, .01, shape, 1000000000, 250, 2),
             b = reference_request(1000, .01, shape, (UINT64_C(1) << 63) + 12345, 250, 2);
        const auto x = hr::convert(a), y = hr::convert(b);
        CHECK(x.status == Status::ok && y.status == Status::ok && x.drift_begin == y.drift_begin &&
              x.drift_end == y.drift_end && x.slice_mean == y.slice_mean);
    }
    CHECK(hr::convert(reference_fault(33)).status == Status::overflow);
}
void fallback() {
    auto g = std::make_unique<hjb_candidate::Grid>();
    for (unsigned k : {1U, 2U, 19U, 26U, 27U, 34U, 36U}) {
        auto r = reference_fault(k);
        auto refused = hr::build(*g, r, {.4, .3, .4}, 64, false);
        CHECK(refused.status != Status::ok && !g->ready());
        auto b = hr::build(*g, r, {.4, .3, .4}, 64, true);
        CHECK(b.status == Status::ok && b.selection == hr::Selection::zero_drift && g->ready());
        const auto e = hjb_candidate::evaluate(*g, 0, 1);
        CHECK(e.b == 0 && e.c == 0);
    }
    for (unsigned k : {3U, 10U, 13U, 16U, 24U, 25U, 28U, 29U}) {
        auto b = hr::build(*g, reference_fault(k), {.4, .3, .4}, 64, true);
        CHECK(b.status != Status::ok && !g->ready() && b.selection == hr::Selection::none);
    }
}
void bridge() {
    auto guarded = std::make_unique<hr::Reference>();
    auto frame = reference_request();
    CHECK(guarded->rebuild(frame, {.4, .3, .4}).status == Status::ok);
    CHECK(guarded->evaluate(frame.context, frame.plan.start, 1).status == Status::ok);
    auto changed = frame.context;
    ++changed.latest_publication_event;
    CHECK(guarded->evaluate(changed, frame.plan.start, 1).status == Status::stale);
    changed = frame.context;
    ++changed.mapping_version;
    CHECK(guarded->evaluate(changed, frame.plan.start, 1).status == Status::incompatible);
    changed = frame.context;
    --changed.now.value;
    CHECK(guarded->evaluate(changed, frame.plan.start, 1).status == Status::future);
    auto expired = reference_fault(2);
    CHECK(guarded->rebuild(expired, {.4, .3, .4}, 64, true).status == Status::ok);
    CHECK(guarded->evaluate(expired.context, expired.plan.start, 1).status == Status::ok);
    changed = expired.context;
    changed.now.value = guarded->result().reference_until.value + 1;
    CHECK(guarded->evaluate(changed, changed.now, 1).status == Status::stale);
    frame.forecast.source++;
    CHECK(guarded->rebuild(frame, {.4, .3, .4}, 64, true).status == Status::incompatible);
    CHECK(guarded->evaluate(frame.context, frame.plan.start, 1).status == Status::wrong_state);

    auto g = std::make_unique<hjb_candidate::Grid>();
    auto r = reference_request();
    auto b = hr::build(*g, r, {.4, .3, .4}, 128);
    CHECK(b.status == Status::ok && b.selection == hr::Selection::informed);
    auto v = hjb_candidate::evaluate(*g, 0, 1);
    auto exact = informed_hjb::evaluate({.4, .3, .4, .01}, 1, 1);
    CHECK(near(v.value, exact.value, 1e-9) &&
          near(v.unconstrained_sell_rate, exact.unconstrained_sell_rate, 1e-9));
    r.forecast.source++;
    CHECK(hr::build(*g, r, {.4, .3, .4}, 128, true).status == Status::incompatible && !g->ready());
    r = reference_request();
    CHECK(hr::build(*g, r, {0, .3, .4}).status == Status::invalid && !g->ready());
}
void scale() {
    auto g = std::make_unique<hjb_candidate::Grid>();
    auto r = reference_request();
    CHECK(hr::build(*g, r, {.4, .3, .4}, 128).status == Status::ok);
    auto a = hjb_candidate::evaluate(*g, .413, 2);
    r.forecast.mean *= 2;
    r.forecast.q10 *= 2;
    r.forecast.q50 *= 2;
    r.forecast.q90 *= 2;
    r.forecast.residual_second_moment *= 4;
    CHECK(hr::build(*g, r, {.8, .6, .8}, 128).status == Status::ok);
    auto b = hjb_candidate::evaluate(*g, .413, 2);
    CHECK(near(a.unconstrained_sell_rate, b.unconstrained_sell_rate) && near(2 * a.value, b.value));
}
void publisher() {
    PublishedFixture f;
    CHECK(f.exact_labels > 512 && f.model.config.labels.max_wait.value == 0);
    auto r = f.request();
    auto g = std::make_unique<hjb_candidate::Grid>();
    auto b = hr::build(*g, r, {.4, .3, .4});
    CHECK(b.status == Status::ok && b.selection == hr::Selection::informed &&
          near(b.conversion.slice_mean, r.forecast.mean));
    r.mapping.label_max_wait = {1};
    CHECK(hr::build(*g, r, {.4, .3, .4}, 64, true).status == Status::incompatible && !g->ready());
}
void matrix() {
    unsigned count{};
    auto g = std::make_unique<hjb_candidate::Grid>();
    for_each_reference([&](unsigned id, unsigned, unsigned, double, const hr::Request& r) {
        count = id;
        const auto b = hr::build(*g, r, {.4, .3, .4}, 64);
        CHECK(b.status == Status::ok && g->ready() && b.selection == hr::Selection::informed);
        const auto e = hjb_candidate::evaluate(*g, b.conversion.duration_seconds, 1);
        CHECK(e.status == Status::ok && e.at_terminal && e.b == 0 && e.c == 0 && e.a == .4);
    });
    CHECK(count == 576);
}
void rounding() {
    auto r = reference_request();
    const int previous = std::fegetround();
    (void)std::fesetround(FE_UPWARD);
    auto c = hr::convert(r);
    (void)std::fesetround(previous);
    CHECK(c.status == Status::invalid);
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::runtime_error("group");
        const std::string_view s = argv[1];
        if (s == "domain")
            domain();
        else if (s == "units")
            units();
        else if (s == "profiles")
            profiles();
        else if (s == "provenance")
            provenance_check();
        else if (s == "time")
            time();
        else if (s == "window")
            window();
        else if (s == "epoch")
            epoch();
        else if (s == "fallback")
            fallback();
        else if (s == "bridge")
            bridge();
        else if (s == "scale")
            scale();
        else if (s == "publisher")
            publisher();
        else if (s == "matrix")
            matrix();
        else if (s == "rounding")
            rounding();
        else
            throw std::runtime_error("group");
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
