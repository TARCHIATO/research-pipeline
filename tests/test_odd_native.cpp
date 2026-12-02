#include "research/odd_native.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
using namespace research;
namespace on = odd_native;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
template <class F> void rejected(F&& f) {
    bool fail = false;
    try {
        f();
    } catch (const std::exception&) {
        fail = true;
    }
    CHECK(fail);
}
learning::Model model() {
    learning::Model m{};
    m.config.split = {{600000000}, {700000000}, {800000000}, {0}};
    m.config.available = {500000000};
    m.config.version = 72;
    m.config.tick = {10000};
    m.config.labels = {{100000000}, {1000000000}, {0}, {2000000}, {1000}};
    m.normalizer = {1,           {0, 2, 0, std::log(1100.)},      {1, 1, 1, 1}, 1024,
                    {400000000}, m.config.split.validation_begin, Status::ok};
    m.intercept = 0;
    m.coefficients = {.1, 0, .01, 0};
    m.global = {1024, .0004, -.02, 0, .02};
    m.by_sign = {{{512, .0004, -.02, 0, .02}, {512, .0004, -.02, 0, .02}}};
    m.status = Status::ok;
    return m;
}
native_actor::Config actor(const on::Binding& b) {
    native_actor::Config c{};
    c.policy = native_actor::Policy::learned;
    c.forecast = b.forecast;
    return c;
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        const std::string g = argv[1];
        auto m = model();
        CHECK(odd_forecast::valid(m));
        if (g == "plain")
            rejected([&] { (void)on::prepare(learning::encode_model(m), {1000000000}); });
        else if (g == "asymmetry") {
            m.intercept = .01;
            rejected([&] {
                (void)on::prepare("RPODDFORECAST072\n" + learning::encode_model(m), {1000000000});
            });
        } else if (g == "version") {
            m.config.version = 1;
            rejected([&] { (void)on::prepare(odd_forecast::encode(m), {1000000000}); });
        } else if (g == "epoch")
            rejected([&] { (void)on::prepare(odd_forecast::encode(m), {0}); });
        else if (g == "future") {
            m.config.split = {{3000000000000}, {9000000000000}, {24000000000000}, {0}};
            m.normalizer.fitted_before = m.config.split.validation_begin;
            m.config.available = {999999000};
            CHECK(odd_forecast::valid(m));
            rejected([&] { (void)on::prepare(odd_forecast::encode(m), {1000000000}); });
        } else if (g == "tick" || g == "latency" || g == "horizon" || g == "fee" ||
                   g == "instrument") {
            if (g == "tick")
                m.config.tick = {100};
            if (g == "latency")
                m.config.labels.latency = {200000000};
            if (g == "horizon")
                m.config.labels.horizon = {2000000000};
            if (g == "fee")
                m.config.labels.fee_per_side = {0};
            if (g == "instrument")
                m.config.instrument = 2;
            CHECK(odd_forecast::valid(m));
            rejected([&] { (void)on::prepare(odd_forecast::encode(m), {1000000000}); });
        } else {
            if (g == "support") {
                m.config.minimum_bucket = 2;
                m.by_sign[0].count = 64;
                m.by_sign[1].count = 960;
            }
            const auto wrapper = odd_forecast::encode(m);
            const auto b = on::prepare(wrapper, {1000000000});
            auto source = native_actor::source_profile(actor(b));
            if (g == "hashes") {
                CHECK(b.wrapper == provenance::sha256(wrapper) &&
                      b.payload == provenance::sha256(learning::encode_model(m)) &&
                      b.wrapper != b.payload);
                CHECK(source.account.published_forecast.model_version == 72 &&
                      !source.account.published_forecast.allow_zero_reference &&
                      source.account.published_forecast.minimum_support == 128);
            } else if (g == "padding") {
                auto bad = b.forecast;
                bad.model[bad.model_size] = 'x';
                CHECK(native_forecast::validate(bad, source.account) != Status::ok);
                bad = b.forecast;
                bad.model[5] ^= 1;
                CHECK(native_forecast::validate(bad, source.account) != Status::ok);
            } else if (g == "controls") {
                auto original = m;
                original.config.version = 1;
                original.intercept = .01;
                auto baseline = actor(b);
                const auto raw = learning::encode_model(original);
                baseline.forecast = {};
                baseline.forecast.enabled = true;
                baseline.forecast.model_size = static_cast<std::uint16_t>(raw.size());
                std::copy(raw.begin(), raw.end(), baseline.forecast.model.begin());
                const auto expected = native_actor::source_profile(baseline);
                source.forecast = expected.forecast;
                source.account.published_forecast = expected.account.published_forecast;
                CHECK(encode_source_config(source).value.bytes ==
                      encode_source_config(expected).value.bytes);
            } else if (g == "roundtrip") {
                const auto bytes = encode_source_config(source);
                CHECK(bytes);
                const auto copy = decode_source_config(bytes.value.view());
                CHECK(copy && copy.value.forecast.artifact() == b.forecast.artifact() &&
                      encode_source_config(copy.value).value.bytes == bytes.value.bytes);
            } else if (g == "publisher" || g == "support" || g == "barrier") {
                native_forecast::Producer p(b.forecast, source.account);
                p.snapshot();
                Observation q{
                    {source.account.identity, 1, {1000000000}, {1000000205}, Quality::valid, true},
                    {99990000},
                    {100010000},
                    {250},
                    {850}};
                q = p.adapt(q);
                auto published = p.observe(q, q.stamp.available, 100);
                CHECK(published.model_version == 72 && published.model_sha256 == b.payload &&
                      published.based_on_event == 100);
                if (g == "support")
                    CHECK(published.origin == ForecastOrigin::absent &&
                          published.reason == Status::unavailable && published.support == 0);
                else {
                    const auto expected =
                        odd_forecast::predict(m, p.state().features, q.stamp.available);
                    CHECK(expected && published.origin == ForecastOrigin::learned &&
                          published.mean == expected.value.mean &&
                          published.residual_second_moment == expected.value.variance &&
                          published.q10 == expected.value.q10 &&
                          published.q90 == expected.value.q90);
                }
                if (g == "barrier") {
                    p.invalidate();
                    q.stamp.sequence++;
                    q.stamp.available.value += 1000000;
                    published = p.observe(p.adapt(q), q.stamp.available, 101);
                    CHECK(published.origin == ForecastOrigin::absent);
                    p.snapshot();
                    q.stamp.sequence++;
                    q.stamp.available.value += 1000000;
                    published = p.observe(p.adapt(q), q.stamp.available, 102);
                    CHECK(published.origin == ForecastOrigin::learned);
                }
            } else
                throw std::runtime_error("unknown group");
        }
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
