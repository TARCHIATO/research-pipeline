#pragma once
#include "learned_actor_fixture.hpp"
#include "research/native_design.hpp"
namespace research::qualification::design {
namespace nd = native_design;
// Scalar controls only. These are not fitted models, market data or campaign results.
inline std::vector<nd::CaseMetric> rows(nd::Cohort cohort, unsigned candidate, double mean = .01,
                                        double mdd = .04, double exposure = 1) {
    std::vector<nd::CaseMetric> out;
    for (unsigned f = 0; f < 8; ++f)
        if ((nd::mask(cohort) >> f) & 1U)
            for (unsigned n = 0; n < nd::per_family(cohort); ++n) {
                nd::CaseMetric c{};
                c.family = f;
                c.ordinal = n;
                c.simple_return = candidate == 13 ? .000001 : mean + .0001 * static_cast<double>(n);
                c.mdd = candidate == 13 ? 0 : mdd;
                c.exposure = candidate == 13 ? 0 : exposure;
                out.push_back(c);
            }
    return out;
}
inline nd::ValidationGrid grid() {
    nd::ValidationGrid g{};
    for (unsigned id = 1; id <= 13; ++id) {
        auto r = rows(nd::Cohort::validation, id,
                      id == 7               ? .03
                      : id >= 4 && id <= 12 ? .02
                                            : .01,
                      id >= 4 && id <= 12 ? .02 : .04, 1);
        std::copy(r.begin(), r.end(), g[id - 1].begin());
    }
    return g;
}
inline native_forecast::Config model(unsigned slot) {
    auto m = learned_actor_model();
    m.config = nd::training_config(slot);
    m.normalizer.training_until = {1000000000000ULL};
    m.normalizer.fitted_before = m.config.split.validation_begin;
    return learned_actor_config(m).forecast;
}
inline PublishedForecast publication() {
    PublishedForecast p{};
    p.source = 81;
    p.based_on_event = 7;
    p.model_version = 1;
    p.support = 128;
    p.model_sha256 = provenance::sha256("public-control-not-fitted");
    p.basis = {{1, 1, 1}, 7, {100}, {100}, Quality::valid, true};
    p.available = {100};
    p.valid_until = {2000000};
    p.latency = {100000000};
    p.horizon = {1000000000};
    p.origin = ForecastOrigin::learned;
    p.reason = Status::ok;
    p.residual_second_moment = .1;
    p.q10 = -.1;
    p.q90 = .1;
    return p;
}
} // namespace research::qualification::design
