#include "research/native_design.hpp"
#include "research/build.hpp"
#include "research/closeout.hpp"
#include "research/native_features.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace research::native_design {
const std::array<Candidate, 13>& candidates() noexcept {
    static const auto registry = []() {
        std::array<Candidate, 13> a{};
        for (std::uint32_t i = 0; i < 3; ++i)
            a[i] = {i + 1, Policy::simple, {static_cast<std::int64_t>(2U << i)}, 3, 0, false};
        constexpr std::array<std::uint32_t, 3> ridge{1000000, 10000000, 100000000};
        for (std::uint32_t i = 0; i < 9; ++i)
            a[i + 3] = {i + 4, Policy::learned, {static_cast<std::int64_t>(2U << (i % 3))},
                        i / 3, ridge[i / 3],    true};
        a[12] = {13, Policy::cash, {4}, 3, 0, false};
        return a;
    }();
    return registry;
}
std::uint32_t mask(Cohort c) noexcept {
    return c == Cohort::train        ? 7U
           : c == Cohort::validation ? 47U
           : c == Cohort::reserved   ? 255U
                                     : 0U;
}
std::uint32_t per_family(Cohort c) noexcept {
    return c == Cohort::train        ? 4U
           : c == Cohort::validation ? 8U
           : c == Cohort::reserved   ? 16U
                                     : 0U;
}
std::uint32_t count(Cohort c) noexcept {
    unsigned n{};
    for (unsigned f = 0; f < 8; ++f)
        n += (mask(c) >> f) & 1U;
    return n * per_family(c);
}
Result<Time> epoch(Cohort c, std::uint32_t f, std::uint32_t ordinal) noexcept {
    if (f >= 8 || !((mask(c) >> f) & 1U) || ordinal >= per_family(c))
        return {{}, Status::invalid};
    std::uint64_t index{};
    for (unsigned i = 0; i < f; ++i)
        index += (mask(c) >> i) & 1U;
    index = index * per_family(c) + ordinal;
    return {{(c == Cohort::train        ? 1000000000ULL
              : c == Cohort::validation ? 3000000000000ULL
                                        : 9000000000000ULL) +
             index * 100000000000ULL},
            Status::ok};
}
learning::TrainingConfig training_config(std::uint32_t slot) {
    if (slot >= 3)
        throw std::invalid_argument("design model slot");
    learning::TrainingConfig c{};
    c.split = {{3000000000000ULL}, {9000000000000ULL}, {24000000000000ULL}, {0}};
    c.labels = {{100000000}, {1000000000}, {0}, {2000000}, {1000}};
    c.tick = {10000};
    c.available = {2000000000000ULL};
    c.version = slot + 1;
    c.minimum_rows = 512;
    c.minimum_bucket = 128;
    c.maximum_z = 8;
    c.variance_floor = 1e-12;
    constexpr std::array<double, 3> ridge{.001, .01, .1};
    c.ridge = ridge[slot];
    return c;
}
native_actor::Config actor_config(std::uint32_t id, Time time,
                                  const native_forecast::Config& model) {
    if (!id || id > 13)
        throw std::invalid_argument("design candidate");
    const auto candidate = candidates()[id - 1];
    native_actor::Config c{};
    c.epoch = time;
    c.limit = candidate.limit;
    c.liquidate = true;
    c.forecast = model;
    c.policy = candidate.policy == Policy::cash      ? native_actor::Policy::cash
               : candidate.policy == Policy::learned ? native_actor::Policy::learned
                                                     : native_actor::Policy::tracking;
    c.financing = {true, native_financing::act365f, {1000000000}, 50000000, 20000000, 100000000};
    if (candidate.policy == Policy::learned) {
        const auto m = learning::decode_model(model.artifact());
        if (!m)
            throw std::invalid_argument("design canonical model required");
        const auto expected = training_config(candidate.model_slot);
        const auto& actual = m.value.config;
        if (actual.version != expected.version || actual.available != expected.available ||
            actual.split.validation_begin != expected.split.validation_begin ||
            actual.split.test_begin != expected.split.test_begin ||
            actual.split.test_end != expected.split.test_end ||
            actual.split.embargo != expected.split.embargo || actual.ridge != expected.ridge ||
            actual.minimum_rows != 512 || actual.minimum_bucket != 128 || actual.maximum_z != 8 ||
            actual.variance_floor != 1e-12 ||
            m.value.normalizer.training_until.value >= expected.available.value ||
            m.value.normalizer.fitted_before != expected.split.validation_begin)
            throw std::invalid_argument("design training recipe mismatch");
    }
    (void)native_actor::source_profile(c);
    return c;
}
Result<std::uint32_t> quantile_index(std::uint32_t n, std::uint32_t numerator,
                                     std::uint32_t denominator) noexcept {
    if (!n || n > 4095 || !numerator || !denominator || numerator > denominator ||
        denominator > 1000000000)
        return {{}, Status::invalid};
    const auto q = (static_cast<std::uint64_t>(n) * numerator + denominator - 1) / denominator;
    return {static_cast<std::uint32_t>(q - 1), Status::ok};
}
std::uint64_t reference_coverage(const Observation& q, Time left, Time right) noexcept {
    if (right.value <= left.value || right.value - left.value > native_scenario::cadence ||
        q.stamp.quality != Quality::valid || !q.stamp.sequence ||
        q.stamp.available.value > left.value || q.stamp.available.value > UINT64_MAX - 5000001 ||
        q.bid.value <= 0 || q.ask.value < q.bid.value)
        return 0;
    const auto end = std::min(right.value, q.stamp.available.value + 5000001);
    return end > left.value ? end - left.value : 0;
}
std::uint64_t forecast_coverage(const PublishedForecast& p, Identity identity, Digest model,
                                std::uint64_t version, std::uint64_t observation, Time left,
                                Time right) noexcept {
    if (!version || !observation ||
        !std::any_of(model.begin(), model.end(), [](auto v) { return v != 0; }) ||
        p.origin != ForecastOrigin::learned || p.reason != Status::ok || p.source != 81 ||
        p.support < 128 || p.model_version != version || p.model_sha256 != model ||
        p.based_on_event != observation || p.basis.identity != identity ||
        p.basis.quality != Quality::valid || !p.basis.sequence ||
        p.basis.available.value > p.available.value || p.available.value > left.value ||
        p.latency.value != 100000000 || p.horizon.value != 1000000000 || !std::isfinite(p.mean) ||
        !std::isfinite(p.residual_second_moment) || p.residual_second_moment < 0 ||
        !std::isfinite(p.q10) || !std::isfinite(p.q50) || !std::isfinite(p.q90) || p.q10 > p.q50 ||
        p.q50 > p.q90)
        return 0;
    Observation q{};
    q.stamp = p.basis;
    q.bid = {1};
    q.ask = {1};
    const auto fresh = reference_coverage(q, left, right);
    const auto expiry = p.valid_until.value == UINT64_MAX ? UINT64_MAX : p.valid_until.value + 1;
    return fresh && expiry > left.value ? std::min(fresh, expiry - left.value) : 0;
}
Statistics aggregate(std::span<const CaseMetric> rows, Cohort cohort, std::uint32_t candidate,
                     std::span<const CaseMetric> cash) noexcept {
    Statistics s{};
    s.rows = static_cast<std::uint32_t>(rows.size());
    if (!candidate || candidate > 13 || rows.size() != count(cohort) || !count(cohort))
        return s;
    if (!cash.empty()) {
        if (candidate == 13 || cash.size() != rows.size())
            return s;
        const auto base = aggregate(cash, cohort, 13);
        if (!base.metrics_defined || !base.constraints_ok)
            return s;
        s.cash_adjusted = true;
    }
    const auto& c = candidates()[candidate - 1];
    bool numbers = true, defined = true;
    std::uint32_t at{};
    double mean = 0, m2 = 0;
    std::array<double, 128> mdds{};
    for (unsigned f = 0; f < 8; ++f)
        if ((mask(cohort) >> f) & 1U)
            for (unsigned ordinal = 0; ordinal < per_family(cohort); ++ordinal) {
                const auto& r = rows[at];
                if (r.family != f || r.ordinal != ordinal)
                    return s;
                ++at;
                const bool finite = std::isfinite(r.simple_return) && r.simple_return > -1 &&
                                    std::isfinite(r.mdd) && r.mdd >= 0 && r.mdd < 1 &&
                                    std::isfinite(r.exposure) && r.exposure >= 0 &&
                                    r.exposure <= static_cast<double>(c.limit.value) + 1e-12 &&
                                    (c.policy != Policy::cash || (r.exposure == 0 && r.mdd == 0));
                numbers = numbers && finite && r.observed_ns == total_ns &&
                          r.fresh_ns == total_ns && r.scored_ns == score_ns &&
                          r.covered_ns <= score_ns && r.risk_breach_ns <= total_ns &&
                          r.capital_breach_ns <= total_ns;
                s.censored += r.censored || !r.return_defined;
                s.faults += r.hard_fault;
                s.breaches += r.capital_breach_ns || r.risk_breach_ns;
                s.uncovered += c.policy != Policy::cash && r.covered_ns < 9500000000ULL;
                defined = defined && r.return_defined && !r.censored && !r.hard_fault;
                if (finite) {
                    const auto value =
                        r.simple_return - (cash.empty() ? 0 : cash[at - 1].simple_return);
                    const auto delta = value - mean;
                    mean += delta / static_cast<double>(at);
                    m2 += delta * (value - mean);
                    mdds[at - 1] = r.mdd;
                    s.mean_mdd += r.mdd / static_cast<double>(rows.size());
                    s.mean_exposure += r.exposure / static_cast<double>(rows.size());
                    s.family_exposure[f] += r.exposure / per_family(cohort);
                }
            }
    s.constraints_ok = s.breaches == 0;
    s.coverage_ok = s.uncovered == 0;
    if (!numbers || !defined || !std::isfinite(mean) || !std::isfinite(m2) || m2 < 0)
        return s;
    s.metrics_defined = true;
    s.mean = mean;
    s.sd = std::sqrt(m2 / static_cast<double>(rows.size() - 1));
    s.sharpe_defined = std::isfinite(s.sd) && s.sd > 1e-12;
    if (s.sharpe_defined) {
        s.sharpe = s.mean / s.sd;
        s.sharpe_defined = std::isfinite(s.sharpe);
    }
    std::sort(mdds.begin(), mdds.begin() + static_cast<std::ptrdiff_t>(rows.size()));
    s.mdd95 = mdds[quantile_index(s.rows, 95, 100).value];
    s.worst_mdd = mdds[rows.size() - 1];
    return s;
}
double exposure_gap(const Statistics& learned, const Statistics& reference, Cohort c) noexcept {
    if (!learned.metrics_defined || !reference.metrics_defined || reference.mean_exposure <= 0 ||
        !count(c))
        return std::numeric_limits<double>::infinity();
    double gap{};
    for (unsigned f = 0; f < 8; ++f)
        if ((mask(c) >> f) & 1U) {
            const auto a = learned.family_exposure[f], b = reference.family_exposure[f];
            if (b == 0) {
                if (a != 0)
                    return std::numeric_limits<double>::infinity();
            } else
                gap = std::max(gap, std::abs(a - b) / b);
        }
    return gap;
}
namespace {
bool eligible(const Statistics& s) noexcept {
    return s.cash_adjusted && s.metrics_defined && s.sharpe_defined && s.constraints_ok &&
           s.coverage_ok;
}
} // namespace
Selection select(const ValidationGrid& grid) noexcept {
    Selection out{};
    out.statistics[12] = aggregate(grid[12], Cohort::validation, 13);
    for (unsigned i = 0; i < 12; ++i)
        out.statistics[i] = aggregate(grid[i], Cohort::validation, i + 1, grid[12]);
    for (unsigned id = 4; id <= 12; ++id) {
        const auto& a = out.statistics[id - 1];
        if (!eligible(a) || a.mean <= 0)
            continue;
        unsigned baseline{};
        double nearest = std::numeric_limits<double>::infinity();
        for (unsigned ref = 1; ref <= 3; ++ref) {
            const auto& b = out.statistics[ref - 1];
            if (!eligible(b) || b.mean_exposure <= 0)
                continue;
            const auto distance = std::abs(a.mean_exposure - b.mean_exposure);
            if (distance < nearest) {
                nearest = distance;
                baseline = ref;
            }
        }
        if (!baseline)
            continue;
        const auto& b = out.statistics[baseline - 1];
        const auto gap = exposure_gap(a, b, Cohort::validation);
        if (gap > .1 + 1e-12 || a.mean_mdd > b.mean_mdd + 1e-12)
            continue;
        if (!out.candidate || a.mean > out.statistics[out.candidate - 1].mean ||
            (a.mean == out.statistics[out.candidate - 1].mean &&
             a.sharpe > out.statistics[out.candidate - 1].sharpe)) {
            out.candidate = id;
            out.baseline = baseline;
            out.exposure_gap = gap;
        }
    }
    return out;
}
Goal assess_reserved(std::span<const CaseMetric> learned, std::span<const CaseMetric> reference,
                     std::span<const CaseMetric> cash, const Selection& locked,
                     Bounds bounds) noexcept {
    if (locked.candidate < 4 || locked.candidate > 12 || locked.baseline < 1 ||
        locked.baseline > 3 || !bounds.valid || bounds.replicates != 4095 ||
        !std::isfinite(bounds.net_lower) || !std::isfinite(bounds.sharpe_delta_lower) ||
        !std::isfinite(bounds.mean_mdd_delta_upper))
        return Goal::inconclusive;
    const auto a = aggregate(learned, Cohort::reserved, locked.candidate, cash),
               b = aggregate(reference, Cohort::reserved, locked.baseline, cash),
               c = aggregate(cash, Cohort::reserved, 13);
    if (!eligible(a) || !eligible(b) || !c.metrics_defined || !c.constraints_ok ||
        b.mean_exposure <= 0)
        return Goal::inconclusive;
    return bounds.net_lower > 0 && bounds.sharpe_delta_lower > 0 &&
                   bounds.mean_mdd_delta_upper < 0 &&
                   exposure_gap(a, b, Cohort::reserved) <= .1 + 1e-12 &&
                   a.mdd95 <= b.mdd95 + 1e-12 && a.worst_mdd <= b.worst_mdd + 1e-12
               ? Goal::criteria_met
               : Goal::not_demonstrated;
}
std::string specification() {
    std::string s(contract);
    s += "registry\n";
    for (const auto& c : candidates())
        s += std::to_string(c.id) + " " + std::to_string(static_cast<unsigned>(c.policy)) + " " +
             std::to_string(c.limit.value) + " " + std::to_string(c.model_slot) + " " +
             std::to_string(c.ridge_ppb) + " " + std::to_string(c.selectable) + "\n";
    s += "key_derivation "
         "future_SHA256_RPNATIVECASE060_newline_external_hex_newline_cohort_space_family_space_"
         "ordinal_newline_then_root32 no_policy_in_case_key "
         "bootstrap_domain_RPNATIVEBOOT060_after_reserved_close\n";
    s += "precision money_and_time_integers128_ratios_double_rel1e-12_abs1e-14 "
         "no_tolerance_on_canonical_codecs_or_hashes\n";
    return s;
}
std::vector<Artifact> components() {
    std::vector<Artifact> a;
    const auto text = [&](const char* name, std::string_view bytes) {
        a.push_back({name, std::string(bytes)});
    };
    text("specification.txt", specification());
    text("generator.contract", native_scenario::contract);
    text("venue.contract", native_venue::contract);
    text("collector.contract", native_risk::contract);
    text("actor.contract", native_actor::contract);
    text("model.contract", native_actor::model_contract);
    text("closeout.contract", closeout_contract);
    text("financing.contract", native_financing::contract);
    text("evaluator.contract", native_evaluator::contract);
    text("replay.contract", native_actor_journal::contract);
    text("family.contract", native_family::contract);
    text("features.contract", native_features::contract);
    for (auto id : {1U, 2U, 3U, 13U}) {
        const auto cfg = actor_config(id, {1000000000});
        const auto source = encode_source_config(native_actor::source_profile(cfg));
        if (!source)
            throw std::logic_error("design source template");
        text(("source-" + std::to_string(id) + ".bin").c_str(),
             {reinterpret_cast<const char*>(source.value.bytes.data()), source.value.size});
    }
    const auto c = actor_config(2, {1000000000});
    const auto f = native_financing::encode(c.financing);
    const auto e = native_evaluator::encode(native_evaluator::configuration(c));
    text("financing.bin", {reinterpret_cast<const char*>(f.value.bytes.data()), 33});
    text("evaluation-template.bin", {reinterpret_cast<const char*>(e.value.bytes.data()), 69});
    return a;
}
} // namespace research::native_design
