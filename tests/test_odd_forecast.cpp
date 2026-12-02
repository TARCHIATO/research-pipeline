#include "research/odd_forecast.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>
using namespace research;
namespace of = odd_forecast;
#define CHECK(...)                                                                                 \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string(#__VA_ARGS__) + " line " +                        \
                                     std::to_string(__LINE__));                                    \
    } while (false)
learning::TrainingConfig config() {
    learning::TrainingConfig c{};
    c.split = {{3000000000}, {4000000000}, {5000000000}, {0}};
    c.labels = {{1000}, {10000}, {0}, {20000}, {0}};
    c.available = {2000000000};
    c.tick = {10000};
    c.minimum_rows = 32;
    c.minimum_bucket = 2;
    c.version = 72;
    return c;
}
std::vector<data::LabelRow> rows() {
    std::vector<data::LabelRow> out;
    for (unsigned i = 0; i < 128; ++i) {
        data::LabelRow r{};
        auto& f = r.request.features;
        const auto at = 1000000000ULL + i * 1000000ULL;
        f.quote = {{{1, 1, 1}, i + 1, {at}, {at}, Quality::valid, true},
                   {99990000},
                   {100010000},
                   {i % 8 < 6 ? 825 : 275},
                   {i % 8 < 6 ? 275 : 825}};
        f.computed = {at};
        f.valid_until = {at + 20000};
        f.spread = {20000};
        f.spread_ticks = {2};
        f.imbalance = i % 8 < 6 ? .5 : -.5;
        f.ofi_event = {i % 2 ? 110 : -110};
        f.status = Status::ok;
        f.imbalance_known = true;
        r.request = {i + 1, f, {at}, i};
        r.status = data::LabelStatus::mature;
        r.entry_due = {at + 1000};
        r.exit_due = r.mature_at = {at + 11000};
        r.mid_change_twice = static_cast<std::int64_t>(std::llround(
            (.02 * f.imbalance + .1 * static_cast<double>(f.ofi_event.value) / 1100) * 2000000));
        out.push_back(r);
    }
    return out;
}
int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        const std::string g = argv[1];
        auto data = rows();
        auto c = config();
        if (g == "future") {
            c.available = {1000000000};
            CHECK(of::fit(data, c).status == Status::future);
        } else if (g == "incompatible") {
            data[0].entry_due.value++;
            CHECK(of::fit(data, c).status == Status::incompatible);
        } else if (g == "missing") {
            c.minimum_rows = 256;
            CHECK(of::fit(data, c).status == Status::unavailable);
        } else if (g == "numeric") {
            data[0].request.features.imbalance = std::numeric_limits<double>::quiet_NaN();
            CHECK(!of::fit(data, c));
        } else if (g == "cancellation") {
            bool called = false;
            try {
                (void)of::fit(data, c,
                              {[](void* p) {
                                   *static_cast<bool*>(p) = true;
                                   throw std::runtime_error("cancel");
                               },
                               &called});
                CHECK(false);
            } catch (const std::runtime_error&) {
            }
            CHECK(called);
        } else {
            if (g == "constant")
                for (auto& r : data)
                    r.request.features.ofi_event = {0};
            if (g == "collinear")
                for (auto& r : data)
                    r.request.features.ofi_event = {r.request.features.imbalance < 0 ? -110 : 110};
            const auto fit = of::fit(data, c);
            CHECK(fit && of::valid(fit.value));
            const auto& m = fit.value;
            auto f = data[0].request.features;
            f.computed = f.quote.stamp.available = {2100000000};
            f.valid_until = {2100020000};
            if (g == "analytic") {
                CHECK(std::abs(m.coefficients[0] - .01 / 1.001) < 1e-14 &&
                      std::abs(m.coefficients[2] - .01 / 1.001) < 1e-14);
                CHECK(m.normalizer.mean[0] == 0 && m.normalizer.scale[0] == .5);
            } else if (g == "symmetry") {
                const auto a = of::predict(m, f, f.computed);
                f.imbalance = -f.imbalance;
                f.ofi_event.value = -f.ofi_event.value;
                std::swap(f.quote.bid_size, f.quote.ask_size);
                const auto b = of::predict(m, f, f.computed);
                CHECK(a && b && a.value.mean == -b.value.mean);
            } else if (g == "counts") {
                CHECK(m.normalizer.count == 128 && m.global.count == 128 &&
                      m.by_sign[0].count == 32 && m.by_sign[1].count == 96);
            } else if (g == "residuals") {
                double sum{};
                std::vector<double> e;
                for (const auto& r : data) {
                    const auto z = research::data::normalize(r.request.features, m.normalizer);
                    const auto v = static_cast<double>(r.mid_change_twice) / 2000000 -
                                   m.coefficients[0] * z.value[0] - m.coefficients[2] * z.value[2];
                    sum += v * v;
                    e.push_back(v);
                }
                std::sort(e.begin(), e.end());
                CHECK(std::abs(m.global.variance - sum / 128) < 1e-20 && m.global.q10 == e[12] &&
                      m.global.q50 == e[63] && m.global.q90 == e[115]);
            } else if (g == "collinear") {
                CHECK(std::isfinite(m.coefficients[0]) && std::isfinite(m.coefficients[2]) &&
                      of::predict(m, f, f.computed));
            } else if (g == "constant") {
                CHECK(m.coefficients[2] == 0 && m.normalizer.scale[2] == 1);
            } else if (g == "causal") {
                auto extra = data[0];
                extra.request.decision = {3100000000};
                extra.mature_at = {3100011000};
                extra.mid_change_twice = INT64_MAX;
                extra.request.features.imbalance = std::numeric_limits<double>::quiet_NaN();
                data.push_back(extra);
                const auto after = of::fit(data, c);
                CHECK(after && of::encode(after.value) == of::encode(m));
            } else if (g == "codec") {
                const auto text = of::encode(m);
                CHECK(of::decode(text) && of::encode(of::decode(text).value) == text);
                CHECK(!of::decode(learning::encode_model(m)) && !of::decode(text + " "));
                for (std::size_t n = 0; n < text.size(); ++n)
                    CHECK(!of::decode(std::string_view(text).substr(0, n)));
                auto bad = m;
                bad.intercept = .01;
                CHECK(!of::valid(bad) && of::encode(bad).empty());
            } else if (g == "guards") {
                CHECK(of::predict(m, f, {1}).status == Status::future);
                CHECK(of::predict(m, f, {f.valid_until.value + 1}).status == Status::stale);
                f.ofi_event = {1000000000};
                CHECK(of::predict(m, f, f.computed).status == Status::unavailable);
            } else
                throw std::runtime_error("unknown test group");
        }
        std::cout << g << " passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
