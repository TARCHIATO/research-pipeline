#include "research/forecast_model.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <vector>

namespace research::learning {
namespace {
constexpr std::size_t p = data::feature_count;
struct Sum {
    double value{}, correction{};
    void add(double x) noexcept {
        const auto y = x - correction, t = value + y;
        correction = (t - value) - y;
        value = t;
    }
};
bool valid_config(const TrainingConfig& c) noexcept {
    return data::valid_split(c.split) && c.labels.horizon.value > 0 &&
           c.labels.max_quote_gap.value > 0 && c.labels.fee_per_side.value >= 0 &&
           c.tick.value > 0 && c.available.value < c.split.validation_begin.value &&
           c.version != 0 && c.instrument != 0 && c.minimum_rows >= p + 2 &&
           c.minimum_rows <= 1'000'000 && c.minimum_bucket >= 2 && std::isfinite(c.ridge) &&
           c.ridge >= 1e-12 && c.ridge <= 1e6 && std::isfinite(c.variance_floor) &&
           c.variance_floor > 0 && std::isfinite(c.maximum_z) && c.maximum_z > 0;
}
bool valid_distribution(const ResidualDistribution& d) noexcept {
    return d.count > 0 && std::isfinite(d.variance) && d.variance > 0 && std::isfinite(d.q10) &&
           std::isfinite(d.q50) && std::isfinite(d.q90) && d.q10 <= d.q50 && d.q50 <= d.q90;
}
double dot(const data::FeatureVector& a, const data::FeatureVector& b) noexcept {
    Sum out;
    for (std::size_t j = 0; j < p; ++j)
        out.add(a[j] * b[j]);
    return out.value;
}
ResidualDistribution distribution(std::vector<double>& values, double floor,
                                  data::Checkpoint checkpoint) {
    checkpoint();
    if (values.empty())
        return {};
    std::sort(values.begin(), values.end());
    checkpoint();
    Sum second;
    std::size_t progress{};
    for (const auto r : values) {
        if ((progress++ & 255U) == 0)
            checkpoint();
        second.add(r * r);
    }
    const auto n = values.size();
    // Left inverse empirical CDF: index ceil(n * alpha) - 1.
    return {static_cast<std::uint64_t>(n), std::max(floor, second.value / static_cast<double>(n)),
            values[(n + 9) / 10 - 1], values[(n + 1) / 2 - 1], values[(n * 9 + 9) / 10 - 1]};
}
} // namespace
bool valid_model(const Model& m) noexcept {
    if (m.schema != 1 || m.status != Status::ok || !valid_config(m.config) ||
        m.normalizer.status != Status::ok || m.normalizer.version != 1 ||
        m.normalizer.count < m.config.minimum_rows ||
        m.normalizer.training_until.value > m.config.available.value ||
        m.normalizer.fitted_before != m.config.split.validation_begin ||
        !std::isfinite(m.intercept) || !valid_distribution(m.global) ||
        m.global.count != m.normalizer.count || m.by_sign[0].count > m.global.count ||
        m.by_sign[1].count != m.global.count - m.by_sign[0].count)
        return false;
    for (std::size_t j = 0; j < p; ++j)
        if (!std::isfinite(m.coefficients[j]) || !std::isfinite(m.normalizer.mean[j]) ||
            !std::isfinite(m.normalizer.scale[j]) || m.normalizer.scale[j] <= 0)
            return false;
    for (const auto& d : m.by_sign)
        if (d.count != 0 ? (!valid_distribution(d) || d.variance < m.config.variance_floor)
                         : (d.variance != 0 || d.q10 != 0 || d.q50 != 0 || d.q90 != 0))
            return false;
    if (m.global.variance < m.config.variance_floor)
        return false;
    return true;
}
Result<Model> fit(std::span<const data::LabelRow> rows, const TrainingConfig& c) {
    return fit(rows, c, {});
}
Result<Model> fit(std::span<const data::LabelRow> rows, const TrainingConfig& c,
                  data::Checkpoint checkpoint) {
    checkpoint();
    if (!valid_config(c))
        return {};
    Model m;
    m.config = c;
    const auto norm = data::fit_normalizer(rows, c.split, checkpoint);
    if (!norm)
        return {{}, norm.status};
    if (norm.value.count < c.minimum_rows)
        return {{}, Status::unavailable};
    if (norm.value.count > 1'000'000)
        return {{}, Status::capacity};
    if (norm.value.training_until.value > c.available.value)
        return {{}, Status::future};
    m.normalizer = norm.value;
    Sum target;
    std::size_t progress0{};
    for (const auto& row : rows) {
        if ((progress0++ & 255U) == 0)
            checkpoint();
        if (data::membership(row, c.split).fold != data::Fold::train)
            continue;
        const auto& f = row.request.features;
        const auto due = advance(row.request.decision, c.labels.latency);
        const auto earliest_exit = due ? advance(due.value, c.labels.horizon) : Result<Time>{};
        if (!due || !earliest_exit || row.entry_due != due.value ||
            row.exit_due.value < earliest_exit.value.value ||
            row.mature_at.value < row.exit_due.value ||
            f.computed.value > row.request.decision.value ||
            f.quote.stamp.available.value > f.computed.value ||
            f.valid_until.value < row.request.decision.value ||
            f.quote.stamp.identity.instrument != c.instrument ||
            f.quote.bid.value % c.tick.value != 0 || f.quote.ask.value % c.tick.value != 0 ||
            f.spread.value != f.quote.ask.value - f.quote.bid.value ||
            f.spread_ticks.value != (f.quote.ask.value - f.quote.bid.value) / c.tick.value)
            return {{}, Status::incompatible};
        target.add(static_cast<double>(row.mid_change_twice) / (2.0 * money_scale));
    }
    const auto n = static_cast<double>(m.normalizer.count);
    m.intercept = target.value / n;
    std::array<std::array<Sum, p>, p> gram{};
    std::array<Sum, p> rhs{};
    std::size_t progress1{};
    for (const auto& row : rows) {
        if ((progress1++ & 255U) == 0)
            checkpoint();
        if (data::membership(row, c.split).fold != data::Fold::train)
            continue;
        const auto z = data::normalize(row.request.features, m.normalizer);
        if (!z)
            return {{}, z.status};
        const double y =
            static_cast<double>(row.mid_change_twice) / (2.0 * money_scale) - m.intercept;
        for (std::size_t j = 0; j < p; ++j) {
            rhs[j].add(z.value[j] * y);
            for (std::size_t k = 0; k <= j; ++k)
                gram[j][k].add(z.value[j] * z.value[k]);
        }
    }
    std::array<std::array<double, p>, p> lower{};
    data::FeatureVector forward{};
    for (std::size_t j = 0; j < p; ++j) {
        for (std::size_t k = 0; k <= j; ++k) {
            double v = gram[j][k].value / n + (j == k ? c.ridge : 0);
            for (std::size_t t = 0; t < k; ++t)
                v -= lower[j][t] * lower[k][t];
            if (!std::isfinite(v) || (j == k && v <= 0))
                return {{}, Status::overflow};
            lower[j][k] = j == k ? std::sqrt(v) : v / lower[k][k];
        }
        double v = rhs[j].value / n;
        for (std::size_t k = 0; k < j; ++k)
            v -= lower[j][k] * forward[k];
        forward[j] = v / lower[j][j];
    }
    for (std::size_t j = p; j-- > 0;) {
        double v = forward[j];
        for (std::size_t k = j + 1; k < p; ++k)
            v -= lower[k][j] * m.coefficients[k];
        m.coefficients[j] = v / lower[j][j];
    }
    checkpoint();
    std::vector<double> all;
    std::array<std::vector<double>, 2> bins;
    all.reserve(static_cast<std::size_t>(m.normalizer.count));
    std::size_t progress2{};
    for (const auto& row : rows) {
        if ((progress2++ & 255U) == 0)
            checkpoint();
        if (data::membership(row, c.split).fold != data::Fold::train)
            continue;
        const auto z = data::normalize(row.request.features, m.normalizer);
        const auto e = static_cast<double>(row.mid_change_twice) / (2.0 * money_scale) -
                       m.intercept - dot(m.coefficients, z.value);
        if (!std::isfinite(e) || !std::isfinite(e * e))
            return {{}, Status::overflow};
        all.push_back(e);
        bins[row.request.features.imbalance < 0 ? 0U : 1U].push_back(e);
    }
    m.global = distribution(all, c.variance_floor, checkpoint);
    for (std::size_t j = 0; j < 2; ++j)
        m.by_sign[j] = distribution(bins[j], c.variance_floor, checkpoint);
    checkpoint();
    m.status = Status::ok;
    return valid_model(m) ? Result<Model>{m, Status::ok} : Result<Model>{{}, Status::overflow};
}
Result<Prediction> predict(const Model& m, const data::FeatureState& f, Time now) noexcept {
    if (!valid_model(m))
        return {};
    if (f.version != data::feature_schema ||
        f.quote.stamp.identity.instrument != m.config.instrument ||
        f.quote.bid.value % m.config.tick.value != 0 ||
        f.quote.ask.value % m.config.tick.value != 0)
        return {{}, Status::incompatible};
    if (now.value < m.config.available.value || now.value < f.computed.value ||
        f.computed.value < f.quote.stamp.available.value)
        return {{}, Status::future};
    if (now.value > f.valid_until.value)
        return {{}, Status::stale};
    const auto z = data::normalize(f, m.normalizer);
    if (!z)
        return {{}, z.status};
    if (f.spread.value != f.quote.ask.value - f.quote.bid.value ||
        f.spread_ticks.value != (f.quote.ask.value - f.quote.bid.value) / m.config.tick.value)
        return {{}, Status::incompatible};
    for (const auto v : z.value)
        if (std::abs(v) > m.config.maximum_z)
            return {{}, Status::unavailable};
    const auto& bucket = m.by_sign[f.imbalance < 0 ? 0U : 1U];
    const bool pooled = bucket.count < m.config.minimum_bucket;
    const auto& d = pooled ? m.global : bucket;
    Prediction out{};
    out.basis = f.quote.stamp;
    out.available = now;
    out.valid_until = f.valid_until;
    out.latency = m.config.labels.latency;
    out.horizon = m.config.labels.horizon;
    out.model_version = m.config.version;
    out.support = d.count;
    out.pooled = pooled;
    out.mean = m.intercept + dot(m.coefficients, z.value);
    out.variance = d.variance;
    out.q10 = out.mean + d.q10;
    out.q50 = out.mean + d.q50;
    out.q90 = out.mean + d.q90;
    if (!std::isfinite(out.mean) || !std::isfinite(out.q10) || !std::isfinite(out.q50) ||
        !std::isfinite(out.q90))
        return {{}, Status::overflow};
    return {out, Status::ok};
}
std::string encode_model(const Model& m) {
    if (!valid_model(m))
        return {};
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17);
    const auto& c = m.config;
    s << "RPFORECAST001\n"
      << c.split.validation_begin.value << ' ' << c.split.test_begin.value << ' '
      << c.split.test_end.value << ' ' << c.split.embargo.value << '\n'
      << c.labels.latency.value << ' ' << c.labels.horizon.value << ' ' << c.labels.max_wait.value
      << ' ' << c.labels.max_quote_gap.value << ' ' << c.labels.fee_per_side.value << '\n'
      << c.tick.value << ' ' << c.available.value << ' ' << c.version << ' ' << c.minimum_rows
      << ' ' << c.minimum_bucket << ' ' << c.instrument << ' ' << c.ridge << ' ' << c.variance_floor
      << ' ' << c.maximum_z << '\n';
    const auto& n = m.normalizer;
    s << n.count << ' ' << n.training_until.value << ' ' << n.fitted_before.value << '\n';
    for (const auto v : n.mean)
        s << v << ' ';
    s << '\n';
    for (const auto v : n.scale)
        s << v << ' ';
    s << '\n';
    for (const auto v : m.coefficients)
        s << v << ' ';
    s << '\n' << m.intercept << '\n';
    const auto put = [&](const ResidualDistribution& d) {
        s << d.count << ' ' << d.variance << ' ' << d.q10 << ' ' << d.q50 << ' ' << d.q90 << '\n';
    };
    put(m.global);
    for (const auto& d : m.by_sign)
        put(d);
    return s.str();
}
Result<Model> decode_model(std::string_view text) {
    if (text.size() > 65536)
        return {{}, Status::capacity};
    std::istringstream s{std::string(text)};
    s.imbue(std::locale::classic());
    std::string magic;
    std::getline(s, magic);
    if (magic != "RPFORECAST001")
        return {};
    Model m;
    auto& c = m.config;
    auto& n = m.normalizer;
    s >> c.split.validation_begin.value >> c.split.test_begin.value >> c.split.test_end.value >>
        c.split.embargo.value >> c.labels.latency.value >> c.labels.horizon.value >>
        c.labels.max_wait.value >> c.labels.max_quote_gap.value >> c.labels.fee_per_side.value >>
        c.tick.value >> c.available.value >> c.version >> c.minimum_rows >> c.minimum_bucket >>
        c.instrument >> c.ridge >> c.variance_floor >> c.maximum_z >> n.count >>
        n.training_until.value >> n.fitted_before.value;
    for (auto& v : n.mean)
        s >> v;
    for (auto& v : n.scale)
        s >> v;
    for (auto& v : m.coefficients)
        s >> v;
    s >> m.intercept;
    const auto get = [&](ResidualDistribution& d) {
        s >> d.count >> d.variance >> d.q10 >> d.q50 >> d.q90;
    };
    get(m.global);
    for (auto& d : m.by_sign)
        get(d);
    if (!s)
        return {};
    s >> std::ws;
    if (!s.eof())
        return {};
    m.status = n.status = Status::ok;
    // Canonical form rejects alternate spellings, signed unsigned fields,
    // truncation, trailing data and silently accepted malformed values.
    return valid_model(m) && encode_model(m) == text ? Result<Model>{m, Status::ok}
                                                     : Result<Model>{};
}
} // namespace research::learning
