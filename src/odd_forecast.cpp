#include "research/odd_forecast.hpp"
#include <algorithm>
#include <cmath>
#include <vector>
namespace research::odd_forecast {
namespace {
struct Sum {
    double value{}, correction{};
    void add(double x) noexcept {
        const auto y = x - correction, t = value + y;
        correction = (t - value) - y;
        value = t;
    }
};
learning::ResidualDistribution distribution(std::vector<double>& values, double floor,
                                            data::Checkpoint checkpoint) {
    checkpoint();
    if (values.empty())
        return {};
    std::sort(values.begin(), values.end());
    checkpoint();
    Sum second;
    std::size_t i{};
    for (auto x : values) {
        if ((i++ & 255U) == 0)
            checkpoint();
        second.add(x * x);
    }
    const auto n = values.size();
    return {static_cast<std::uint64_t>(n), std::max(floor, second.value / static_cast<double>(n)),
            values[(n + 9) / 10 - 1], values[(n + 1) / 2 - 1], values[(n * 9 + 9) / 10 - 1]};
}
} // namespace
bool valid(const learning::Model& m) noexcept {
    return learning::valid_model(m) && m.intercept == 0 && m.coefficients[1] == 0 &&
           m.coefficients[3] == 0 && m.normalizer.mean[0] == 0 && m.normalizer.mean[2] == 0;
}
Result<learning::Model> fit(std::span<const data::LabelRow> rows, const learning::TrainingConfig& c,
                            data::Checkpoint checkpoint) {
    // Reuse the complete original configuration/label/time validation. This is offline.
    const auto checked = learning::fit(rows, c, checkpoint);
    if (!checked)
        return checked;
    auto m = checked.value;
    const auto n = static_cast<double>(m.normalizer.count);
    std::array<Sum, 2> squares{};
    std::size_t progress{};
    for (const auto& row : rows) {
        if ((progress++ & 255U) == 0)
            checkpoint();
        if (data::membership(row, c.split).fold != data::Fold::train)
            continue;
        const auto x = data::feature_vector(row.request.features);
        if (!x)
            return {{}, x.status};
        squares[0].add(x.value[0] * x.value[0]);
        squares[1].add(x.value[2] * x.value[2]);
    }
    for (unsigned j = 0; j < 2; ++j) {
        const auto k = j * 2;
        m.normalizer.mean[k] = 0;
        const auto v = squares[j].value / n;
        if (!std::isfinite(v) || v < 0)
            return {{}, Status::overflow};
        m.normalizer.scale[k] = v > 0 ? std::sqrt(v) : 1;
    }
    std::array<Sum, 3> gram{};
    std::array<Sum, 2> rhs{};
    progress = 0;
    for (const auto& row : rows) {
        if ((progress++ & 255U) == 0)
            checkpoint();
        if (data::membership(row, c.split).fold != data::Fold::train)
            continue;
        const auto z = data::normalize(row.request.features, m.normalizer);
        if (!z)
            return {{}, z.status};
        const auto y = static_cast<double>(row.mid_change_twice) / (2.0 * money_scale),
                   a = z.value[0], b = z.value[2];
        gram[0].add(a * a);
        gram[1].add(a * b);
        gram[2].add(b * b);
        rhs[0].add(a * y);
        rhs[1].add(b * y);
    }
    const auto a = gram[0].value / n + c.ridge, b = gram[1].value / n,
               d = gram[2].value / n + c.ridge;
    const auto l00 = std::sqrt(a), l10 = b / l00, remainder = d - l10 * l10;
    if (!std::isfinite(l00) || l00 <= 0 || !std::isfinite(remainder) || remainder <= 0)
        return {{}, Status::overflow};
    const auto l11 = std::sqrt(remainder), f0 = (rhs[0].value / n) / l00,
               f1 = (rhs[1].value / n - l10 * f0) / l11;
    m.intercept = 0;
    m.coefficients = {0, 0, f1 / l11, 0};
    m.coefficients[0] = (f0 - l10 * m.coefficients[2]) / l00;
    std::vector<double> all;
    std::array<std::vector<double>, 2> bins;
    all.reserve(m.normalizer.count);
    progress = 0;
    for (const auto& row : rows) {
        if ((progress++ & 255U) == 0)
            checkpoint();
        if (data::membership(row, c.split).fold != data::Fold::train)
            continue;
        const auto z = data::normalize(row.request.features, m.normalizer);
        Sum prediction_sum;
        for (unsigned j = 0; j < 4; ++j)
            prediction_sum.add(m.coefficients[j] * z.value[j]);
        const auto prediction = prediction_sum.value;
        const auto error =
            static_cast<double>(row.mid_change_twice) / (2.0 * money_scale) - prediction;
        if (!std::isfinite(error * error))
            return {{}, Status::overflow};
        all.push_back(error);
        bins[row.request.features.imbalance < 0 ? 0U : 1U].push_back(error);
    }
    m.global = distribution(all, c.variance_floor, checkpoint);
    for (unsigned j = 0; j < 2; ++j)
        m.by_sign[j] = distribution(bins[j], c.variance_floor, checkpoint);
    return valid(m) ? Result<learning::Model>{m, Status::ok}
                    : Result<learning::Model>{{}, Status::overflow};
}
Result<learning::Prediction> predict(const learning::Model& m, const data::FeatureState& f,
                                     Time now) noexcept {
    return valid(m) ? learning::predict(m, f, now) : Result<learning::Prediction>{};
}
std::string encode(const learning::Model& m) {
    return valid(m) ? "RPODDFORECAST072\n" + learning::encode_model(m) : std::string{};
}
Result<learning::Model> decode(std::string_view s) {
    constexpr std::string_view magic = "RPODDFORECAST072\n";
    if (!s.starts_with(magic))
        return {};
    const auto m = learning::decode_model(s.substr(magic.size()));
    return m && valid(m.value) && encode(m.value) == s ? m : Result<learning::Model>{};
}
} // namespace research::odd_forecast
