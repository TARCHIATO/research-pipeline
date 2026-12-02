#pragma once
#include "research/forecast_publisher.hpp"
#include "research/forecast_study.hpp"
#include "research/hjb_reference.hpp"
#include "research/sha256.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <vector>
namespace research::qualification {
namespace hr = hjb_reference;
inline hr::Request reference_request(std::uint64_t horizon = 1'000'000'000, double mean = .01,
                                     hr::Shape shape = hr::Shape::constant,
                                     std::uint64_t epoch = 1'000'000'000, std::uint64_t latency = 0,
                                     unsigned cut = 0) {
    hr::Request r{};
    auto& m = r.mapping;
    m.identity = {1, 2, 3};
    m.source = 17;
    m.model_version = 23;
    m.version = 1;
    m.model_sha256.fill(11);
    m.definition_sha256.fill(46);
    m.model_available = {10};
    m.available = {20};
    m.valid_until = {epoch + 8 * horizon + 2000};
    m.horizon = {horizon};
    m.latency = {latency};
    m.maximum_basis_age = m.maximum_publication_age = {4 * horizon + 1000};
    m.shape = shape;
    auto& f = r.forecast;
    f.source = m.source;
    f.model_version = m.model_version;
    f.model_sha256 = m.model_sha256;
    f.based_on_event = 101;
    f.basis = {m.identity, 41, {epoch}, {epoch}, Quality::valid, true};
    f.available = {epoch + 100};
    f.valid_until = {epoch + 4 * horizon + latency + 100};
    f.latency = m.latency;
    f.horizon = m.horizon;
    f.mean = mean;
    f.residual_second_moment = .001;
    f.q10 = mean - .02;
    f.q50 = mean;
    f.q90 = mean + .02;
    f.origin = ForecastOrigin::learned;
    f.reason = Status::ok;
    f.support = 512;
    r.context = {f.available, f.basis, 101, 202, m.version};
    r.publication_event = 202;
    r.present = true;
    const auto entry = f.available.value + latency;
    r.plan = {{entry + horizon * cut / 4}, {entry + horizon}};
    return r;
}
template <class F> void for_each_reference(F&& f) {
    unsigned id{};
    for (auto h : {1000ULL, 500000ULL, 1'000'000'000ULL, 10'000'000'000ULL})
        for (double mean : {-.01, 0., .01})
            for (auto shape : {hr::Shape::constant, hr::Shape::linear_to_zero})
                for (unsigned cut : {0U, 2U, 3U})
                    for (unsigned delayed : {0U, 1U})
                        for (unsigned large : {0U, 1U})
                            for (double scale : {1., 2.}) {
                                auto r = reference_request(h, mean * scale, shape,
                                                           large ? (UINT64_C(1) << 63) + 12345
                                                                 : 1'000'000'000,
                                                           delayed ? h / 4 : 0, cut);
                                f(++id, 0U, cut, scale, r);
                            }
}
inline hr::Request reference_fault(unsigned kind) {
    auto r = reference_request();
    auto& f = r.forecast;
    auto& m = r.mapping;
    auto& c = r.context;
    switch (kind) {
    case 1:
        r.present = false;
        r.publication_event = c.latest_publication_event = 0;
        break;
    case 2:
        c.now = {f.valid_until.value + 1};
        r.plan = {{c.now.value}, {c.now.value + 1000}};
        break;
    case 3:
        ++f.source;
        break;
    case 4:
        ++f.model_version;
        break;
    case 5:
        f.model_sha256[0] ^= 1;
        break;
    case 6:
        ++f.basis.sequence;
        break;
    case 7:
        ++f.based_on_event;
        break;
    case 8:
        ++r.publication_event;
        break;
    case 9:
        ++c.mapping_version;
        break;
    case 10:
        f.available = {c.now.value + 1};
        break;
    case 11:
        c.basis.available = {c.now.value + 1};
        f.basis = c.basis;
        break;
    case 12:
        m.available = {c.now.value + 1};
        break;
    case 13:
        f.mean = std::numeric_limits<double>::quiet_NaN();
        break;
    case 14:
        f.residual_second_moment = -1;
        break;
    case 15:
        f.q10 = f.q90 + 1;
        break;
    case 16:
        m.label_max_wait = {1};
        break;
    case 17:
        ++f.horizon.value;
        break;
    case 18:
        ++f.latency.value;
        break;
    case 19:
        f.support = 1;
        break;
    case 20:
        r.plan.start = {c.now.value - 1};
        break;
    case 21:
        ++r.plan.end.value;
        break;
    case 22:
        m.shape = static_cast<hr::Shape>(2);
        break;
    case 23:
        m.definition_sha256.fill(0);
        break;
    case 24:
        c.basis.quality = Quality::invalid;
        f.basis = c.basis;
        break;
    case 25:
        m.maximum_basis_age = {1};
        break;
    case 26:
        f.origin = ForecastOrigin::zero_reference;
        f.reason = Status::unavailable;
        f.mean = f.q10 = f.q50 = f.q90 = 0;
        f.support = 0;
        break;
    case 27:
        f.origin = ForecastOrigin::absent;
        f.reason = Status::unavailable;
        f.valid_until = f.available;
        f.mean = f.residual_second_moment = f.q10 = f.q50 = f.q90 = 0;
        f.support = 0;
        break;
    case 28:
        f.origin = ForecastOrigin::absent;
        f.reason = Status::gap;
        f.valid_until = f.available;
        f.mean = f.residual_second_moment = f.q10 = f.q50 = f.q90 = 0;
        f.support = 0;
        break;
    case 29:
        f.reason = Status::future;
        break;
    case 30:
        f.reason = static_cast<Status>(255);
        break;
    case 31:
        r = reference_request(1000, 1);
        break; // amplitude=1e6 accepted edge
    case 32:
        r = reference_request(1000, 2);
        break;
    case 33:
        r = reference_request(1000, .01, hr::Shape::constant, UINT64_MAX - 2000, 2000);
        r.mapping.valid_until = {UINT64_MAX};
        r.forecast.valid_until = {UINT64_MAX};
        r.plan = {r.context.now, {UINT64_MAX}};
        break;
    case 34:
        c.now = {f.available.value + m.latency.value + m.horizon.value};
        r.plan = {{c.now.value}, {c.now.value + 1000}};
        break;
    case 35:
        r.plan.end = r.plan.start;
        break;
    case 36:
        m.maximum_publication_age = {1};
        c.now = {f.available.value + 2};
        r.plan.start = c.now;
        break;
    default:
        throw std::invalid_argument("fault");
    }
    return r;
}
struct PublishedFixture final {
    learning::Model model{};
    std::string artifact;
    PipelineConfig config{};
    std::vector<data::LabelRow> training;
    std::uint64_t exact_labels{};
    PublishedFixture() {
        const Duration H{500000};
        auto cfg = study::configuration(H);
        cfg.labels.max_wait = {0};
        for (std::size_t i = 0; i < study::train_seeds.size(); ++i) {
            auto t = study::generate(study::Family::persistent_signal, study::train_seeds[i],
                                     study::Cohort::train, i, 2048, H);
            // New exact-window mechanical fixture: decision on the observed
            // grid, rather than the public generator's +10ns decision offset.
            for (auto& request : t.requests)
                request.decision = request.features.quote.stamp.available;
            std::vector<data::QuoteMetadata> w(t.quotes.size());
            std::vector<data::LabelRow> rows(t.requests.size());
            auto count = data::make_labels(t.quotes, t.requests, cfg.labels,
                                           t.quotes.back().stamp.available, w, rows);
            if (!count)
                throw std::runtime_error("exact labels");
            rows.resize(count.value);
            for (const auto& row : rows)
                if (row.status == data::LabelStatus::mature) {
                    if (t.quotes[row.entry_index].stamp.available != row.entry_due ||
                        t.quotes[row.exit_index].stamp.available != row.exit_due)
                        throw std::runtime_error("label timing");
                    ++exact_labels;
                }
            training.insert(training.end(), rows.begin(), rows.end());
        }
        const auto fit = learning::fit(training, cfg);
        if (!fit)
            throw std::runtime_error("fit");
        model = fit.value;
        artifact = learning::encode_model(model);
        config.forecast.horizon = cfg.labels.horizon;
        config.forecast.ttl = {1000000};
        config.order_latency = cfg.labels.latency;
        config.published_forecast = {true,
                                     false,
                                     81,
                                     cfg.version,
                                     128,
                                     provenance::sha256(artifact),
                                     cfg.available,
                                     cfg.labels.latency,
                                     cfg.tick};
    }
    hr::Request request() const {
        const Time now{21000000000};
        const Observation quote{
            {{1, 1, 1}, 1, now, now, Quality::valid, true}, {99999900}, {100000100}, {160}, {40}};
        data::FeatureEngine fe({model.config.tick, config.forecast.ttl});
        const auto state = fe.observe(quote, now);
        if (!state)
            throw std::runtime_error("features");
        learning::ForecastPublisher pub(artifact, config);
        if (!pub.ready())
            throw std::runtime_error("publisher");
        auto f = pub.publish(state.value, now, 1);
        if (f.origin != ForecastOrigin::learned)
            throw std::runtime_error("published");
        auto r = reference_request();
        r.forecast = f;
        auto& m = r.mapping;
        m.identity = f.basis.identity;
        m.source = f.source;
        m.model_version = f.model_version;
        m.model_sha256 = f.model_sha256;
        m.model_available = model.config.available;
        m.available = model.config.available;
        m.valid_until = {now.value + 10000000};
        m.latency = f.latency;
        m.horizon = f.horizon;
        m.label_max_wait = model.config.labels.max_wait;
        m.maximum_basis_age = m.maximum_publication_age = {1000000};
        r.context = {now, f.basis, 1, 2, m.version};
        r.publication_event = 2;
        r.present = true;
        r.plan = {{now.value + f.latency.value}, {now.value + f.latency.value + f.horizon.value}};
        return r;
    }
};
} // namespace research::qualification
