#include "../scenarios/learned_actor_fixture.hpp"
#include <iostream>
using namespace research;
using namespace research::qualification;
namespace na = research::native_actor;
namespace ns = research::native_scenario;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) +                                   \
                                     " line=" + std::to_string(__LINE__));                         \
    } while (false)
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        std::string group = argv[1];
        auto c = learned_actor_config();
        if (group == "contract" || group == "canonical" || group == "legacy" ||
            group == "availability") {
            CHECK(na::valid(c));
            na::Actor a(c);
            const auto& s = a.source_config();
            const auto& p = s.account.published_forecast;
            CHECK(s.forecast.artifact() == c.forecast.artifact() && p.enabled && p.native_enabled &&
                  !p.allow_zero_reference && p.minimum_support == 128 &&
                  p.model_sha256 == provenance::sha256(c.forecast.artifact()));
            CHECK(s.account.risk_control.enabled && s.risk_producer.enabled &&
                  s.account.cost_runtime.enabled && s.service.require_outbox);
            if (group == "canonical") {
                auto x = encode_source_config(s);
                CHECK(x);
                auto y = decode_source_config(x.value.view());
                CHECK(y && y.value.forecast.artifact() == s.forecast.artifact());
            }
            if (group == "legacy") {
                na::Config legacy;
                auto expected = native_protocol::profile();
                expected.account.target.limit = legacy.limit;
                auto x = encode_source_config(expected),
                     y = encode_source_config(na::source_profile(legacy));
                CHECK(x && y && x.value.size == y.value.size &&
                      std::equal(x.value.view().begin(), x.value.view().end(),
                                 y.value.view().begin()));
                legacy.forecast = c.forecast;
                CHECK(!na::valid(legacy));
            }
            if (group == "availability")
                CHECK(p.model_available.value == 500000000 &&
                      p.model_available.value < c.epoch.value - 1000);
        } else if (group == "missing" || group == "tamper" || group == "padding" ||
                   group == "size" || group == "identity" || group == "tick" ||
                   group == "latency" || group == "horizon" || group == "fees" ||
                   group == "future") {
            if (group == "missing")
                c.forecast = {};
            else if (group == "tamper")
                c.forecast.model[0] ^= 1;
            else if (group == "padding")
                c.forecast.model[c.forecast.model_size] = 'x';
            else if (group == "size")
                c.forecast.model_size = UINT16_MAX;
            else {
                auto m = learned_actor_model();
                if (group == "identity")
                    m.config.instrument = 2;
                if (group == "tick")
                    m.config.tick = {1000};
                if (group == "latency")
                    m.config.labels.latency = {1};
                if (group == "horizon")
                    m.config.labels.horizon = {2};
                if (group == "fees")
                    m.config.labels.fee_per_side = {0};
                if (group == "future") {
                    m.config.available = {1100000000};
                    m.config.split = {{1200000000}, {1300000000}, {1400000000}, {0}};
                    m.normalizer.fitted_before = m.config.split.validation_begin;
                }
                c = learned_actor_config(m);
            }
            CHECK(!na::valid(c));
            bool rejected = false;
            try {
                na::Actor a(c);
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            CHECK(rejected);
        } else {
            if (group == "support")
                c = learned_actor_config(learned_actor_model(true));
            if (group == "oos") {
                auto m = learned_actor_model();
                m.config.maximum_z = .1;
                c = learned_actor_config(m);
            }
            auto original = std::string(c.forecast.artifact());
            na::Actor a(c);
            std::unique_ptr<na::Actor> b;
            if (group == "replay")
                b = std::make_unique<na::Actor>(c);
            if (group == "immutable")
                c.forecast.model[0] ^= 1;
            ns::Generator generator({ns::Family::persistent, 0, {1000000000}});
            const unsigned count = group == "full" ? ns::total : 128;
            for (unsigned n = 0; n < count; ++n) {
                auto q = generator.next().value;
                CHECK(a.step(q) == Status::ok);
                if (b)
                    CHECK(b->step(q) == Status::ok && b->engine().digest() == a.engine().digest());
                const auto* f = a.forecast_state();
                CHECK(f && !f->snapshot_required && f->observations == n + 1 &&
                      f->publications == n + 1 && f->features.status == Status::ok &&
                      f->feature_reset == (n == 0));
                CHECK(f->publication.basis == a.engine().observation()->stamp &&
                      f->publication.based_on_event == a.engine().observation_event_sequence());
                if (group == "support" || group == "oos")
                    CHECK(f->publication.origin == ForecastOrigin::absent &&
                          f->publication.reason == Status::unavailable &&
                          a.engine().last_outcome().decision.id == 0);
                else
                    CHECK(f->publication.origin == ForecastOrigin::learned &&
                          f->publication.support >= 128 &&
                          f->publication.model_sha256 == provenance::sha256(original));
                if (group == "features" && n == 100)
                    CHECK(f->features.ofi_event.value == 1100 &&
                          f->features.ofi_since_snapshot.value == 1100);
            }
            CHECK(a.source_config().forecast.artifact() == original);
            if (group == "full") {
                auto v = a.finish();
                CHECK(v.submits > 0 && v.settlements == v.submits && !v.pending_buy.value &&
                      !v.pending_sell.value && !static_cast<unsigned>(v.fault));
            } else if (group == "incomplete") {
                CHECK(a.step(generator.next().value, false) == Status::unavailable &&
                      !a.engine().risk_state().model_available);
            } else if (group == "support" || group == "oos")
                CHECK(!a.view().submits && a.finish().censored);
            else
                CHECK(a.view().model_unavailable == 32 && a.engine().risk_state().model_available);
        }
        std::cout << group << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
