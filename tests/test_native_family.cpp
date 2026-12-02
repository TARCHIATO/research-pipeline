#include "../scenarios/learned_actor_fixture.hpp"
#include "research/native_family.hpp"
#include <iostream>
using namespace research;
namespace nf = native_family;
namespace ns = native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
struct Reentry {
    nf::Driver* driver{};
    bool denied{};
    static void see(void* p, const ns::Quote&, const nf::TruthPoint&) noexcept {
        auto& c = *static_cast<Reentry*>(p);
        c.denied = c.driver->step() == Status::wrong_state;
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string group = argv[1];
        nf::Config config{{ns::Family::persistent, 0, {1000000000}}, nf::Variant::tracking4, {}};
        if (group == "config" || group == "matrix") {
            for (unsigned f = 0; f < 8; ++f)
                for (unsigned v = 0; v < 6; ++v) {
                    auto c = config;
                    c.source.family = static_cast<ns::Family>(f);
                    c.variant = static_cast<nf::Variant>(v);
                    if (v == 4)
                        c.model = qualification::learned_actor_config().forecast;
                    CHECK(nf::valid(c));
                    const auto a = nf::actor_config(c);
                    CHECK(a.limit.value == (v == 1   ? 2
                                            : v == 3 ? 8
                                                     : 4) &&
                          a.liquidate == (v != 5) && a.financing.enabled &&
                          a.policy == (v == 0   ? native_actor::Policy::cash
                                       : v == 4 ? native_actor::Policy::learned
                                                : native_actor::Policy::tracking));
                }
            config.source.family = static_cast<ns::Family>(8);
            CHECK(!nf::valid(config));
            config.source.family = ns::Family::null;
            config.source.ordinal = 32;
            CHECK(!nf::valid(config));
            config.source.ordinal = 0;
            config.variant = static_cast<nf::Variant>(6);
            CHECK(!nf::valid(config));
        } else if (group == "binding") {
            const auto a = nf::binding(config);
            CHECK(a == nf::binding(config) && a.starts_with("RPNATIVEFAMILYBINDING001\n"));
            config.source.family = ns::Family::null;
            CHECK(a != nf::binding(config));
            config.source.family = ns::Family::persistent;
            config.variant = nf::Variant::tracking8;
            CHECK(a != nf::binding(config));
        } else if (group == "missing_model" || group == "wrong_model" || group == "future_model") {
            if (group == "missing_model")
                config.variant = nf::Variant::learned4;
            if (group == "wrong_model")
                config.model = qualification::learned_actor_config().forecast;
            if (group == "future_model") {
                config.variant = nf::Variant::learned4;
                auto m = qualification::learned_actor_model();
                m.config.available = {1100000000};
                m.config.split = {{1200000000}, {1300000000}, {1400000000}, {0}};
                m.normalizer.fitted_before = m.config.split.validation_begin;
                config.model = qualification::learned_actor_config(m).forecast;
            }
            CHECK(!nf::valid(config));
            bool caught{};
            try {
                (void)nf::actor_config(config);
            } catch (const std::invalid_argument&) {
                caught = true;
            }
            CHECK(caught);
        } else if (group == "partial" || group == "idempotent" || group == "reentry") {
            Reentry context;
            nf::Driver driver(config, group == "reentry" ? Reentry::see : nullptr, &context);
            context.driver = &driver;
            for (unsigned n = 0; n < 64; ++n)
                CHECK(driver.step() == Status::ok);
            auto result = driver.finish();
            CHECK(!result.complete && result.status == Status::ok && result.witness.quotes == 64 &&
                  result.evaluation.censored && !result.evaluation.return_defined &&
                  result.actor.finished);
            CHECK(driver.finish().final_state == result.final_state &&
                  driver.step() == Status::wrong_state);
            if (group == "reentry")
                CHECK(context.denied);
        } else {
            const auto family = group == "null"         ? ns::Family::null
                                : group == "weak"       ? ns::Family::weak
                                : group == "decay"      ? ns::Family::decay
                                : group == "inverted"   ? ns::Family::inverted
                                : group == "volatility" ? ns::Family::clustered_volatility
                                : group == "adverse" || group == "gap" ? ns::Family::adverse_gap
                                : group == "thin" ? ns::Family::thinning_liquidity
                                                  : ns::Family::persistent;
            config.source.family = family;
            ns::Generator generator(config.source);
            nf::Monitor monitor(config.source);
            bool injected{};
            for (std::uint32_t n = 0; n < ns::total; ++n) {
                auto q = generator.next().value;
                auto truth = generator.evaluator_truth();
                bool bad = false;
                if (n == 0 && (group == "clock" || group == "sequence" || group == "warmup")) {
                    if (group == "clock")
                        q.event.value++;
                    if (group == "sequence")
                        q.tick++;
                    if (group == "warmup")
                        truth.latent = 1;
                    bad = true;
                }
                if (n == ns::warmup &&
                    (group == "truth" || group == "depth" || group == "spread" ||
                     group == "volume" || group == "latent" || group == "bias" || group == "rate" ||
                     group == "reflect" || group == "latch")) {
                    if (group == "depth")
                        q.bid_size++;
                    if (group == "spread")
                        q.ask++;
                    if (group == "volume")
                        q.executed_bid = 0;
                    if (group == "latent")
                        truth.previous_latent = 0;
                    if (group == "bias")
                        truth.bias++;
                    if (group == "rate")
                        truth.move_rate++;
                    if (group == "reflect")
                        truth.reflected = !truth.reflected;
                    if (group == "truth" || group == "latch")
                        truth.proposed_delta = 2;
                    bad = true;
                }
                if (group == "gap" && n == ns::warmup + 5000) {
                    truth.gap = 0;
                    bad = true;
                }
                auto result = monitor.observe(q, truth);
                if (bad) {
                    CHECK(!result && monitor.witness().quotes == n &&
                          monitor.witness().status != Status::ok);
                    CHECK(!monitor.observe(q, generator.evaluator_truth()));
                    injected = true;
                    break;
                }
                CHECK(result);
                if (group == "oracle" && q.segment != ns::Segment::warmup) {
                    const auto& t = truth;
                    const std::int64_t previous =
                        (q.bid + q.ask) / 2 - 10000 - result.value.realized_delta;
                    auto reflect = [](std::int64_t x) {
                        return x > 64 ? 128 - x : x < -64 ? -128 - x : x;
                    };
                    const auto up = t.move_rate * (500 + t.bias * t.previous_latent),
                               down = t.move_rate * (500 - t.bias * t.previous_latent);
                    const auto expected =
                        up * (reflect(previous + t.gap + 1) - previous) +
                        down * (reflect(previous + t.gap - 1) - previous) +
                        (1000000 - up - down) * (reflect(previous + t.gap) - previous);
                    CHECK(result.value.expected_numerator == expected);
                }
            }
            if (!injected) {
                auto s = monitor.witness();
                CHECK(s.quotes == ns::total && s.warmup == ns::warmup && s.score == ns::score &&
                      s.liquidation == ns::liquidation && s.status == Status::ok);
                if (family == ns::Family::thinning_liquidity)
                    CHECK(s.thin == 2000 && s.zero_flow == 2000 && s.stress == 2000);
                if (family == ns::Family::clustered_volatility)
                    CHECK(s.stress == 5000);
                if (family == ns::Family::adverse_gap)
                    CHECK(s.gaps == 1 && s.stress == 100);
            }
        }
        std::cout << group << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
