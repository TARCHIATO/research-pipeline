#include "research/dimensional.hpp"
#include "research/variance_window.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
using namespace research;
using namespace research::dimensional;
unsigned checks{};
void check(bool x, const char* expression, int line) {
    ++checks;
    if (!x)
        throw std::runtime_error(std::string(expression) + " line " + std::to_string(line));
}
#define CHECK(...) check(static_cast<bool>((__VA_ARGS__)), #__VA_ARGS__, __LINE__)
bool near(double a, double b, double tolerance = 1e-12) {
    return std::abs(a - b) <= tolerance * std::max({1.0, std::abs(a), std::abs(b)});
}
void sigma() {
    constexpr double year = 252 * 6.5 * 3600;
    const auto s = convert_sigma({100 * money_scale}, {.2}, {year}, {10});
    CHECK(s.status == Status::ok);
    CHECK(near(s.sigma.value, 20 / std::sqrt(year)));
    CHECK(s.audit.raw == .2 && s.audit.converted == s.audit.used && s.audit.transformed &&
          !s.audit.bounded);
    CHECK(convert_sigma({0}, {.2}, {year}, {10}).status == Status::invalid);
    CHECK(convert_sigma({100}, {-1}, {year}, {10}).status == Status::invalid);
    CHECK(convert_sigma({100}, {.2}, {0}, {10}).status == Status::invalid);
    CHECK(convert_sigma({100}, {.2}, {year}, {0}).status == Status::invalid);
    CHECK(convert_sigma({money_scale}, {0}, {year}, {10}).sigma.value == 0);
    const auto rejected = convert_sigma({100 * money_scale}, {20000}, {year}, {.1});
    CHECK(rejected.status == Status::infeasible && rejected.audit.converted > .1 &&
          rejected.audit.used == 0);
    for (double bad :
         {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        CHECK(convert_sigma({100}, {bad}, {year}, {10}).status == Status::invalid);
        CHECK(convert_sigma({100}, {.2}, {bad}, {10}).status == Status::invalid);
    }
    CHECK(convert_sigma({std::numeric_limits<std::int64_t>::max()}, {1e308}, {1}, {1e308}).status ==
          Status::overflow);
    CHECK(convert_sigma({1}, {std::numeric_limits<double>::denorm_min()}, {1e308}, {1}).status ==
          Status::overflow);
    for (int i = 1; i <= 1000; ++i) {
        const double annual = static_cast<double>(i) / 100;
        const auto a = convert_sigma({123'450'000}, {annual}, {year}, {100});
        const auto b = convert_sigma({123'450'000}, {annual * 2}, {year * 4}, {100});
        CHECK(a.status == Status::ok && b.status == Status::ok &&
              near(a.sigma.value, b.sigma.value));
    }
}
void density() {
    const std::array<float, 4> input{1, 2, 0, 5};
    std::array<double, 4> out{};
    const auto d = convert_density(input, out, {10'000}, {100}, 1);
    CHECK(d && near(d.value.native_mass, 8) && near(d.value.asset_mass, 800));
    CHECK(near(d.value.integrated_asset_mass, 800) && near(out[1], 20000));
    const auto depths = depth_densities(5, 3, {10'000}, {100}, 256);
    CHECK(depths && near(depths.value.bid.value, 500 / 2.56) &&
          near(depths.value.ask.value, 300 / 2.56));
    auto bad = input;
    bad[3] = -1;
    const auto saved = out;
    CHECK(!convert_density(bad, out, {10'000}, {100}, 1) && out == saved);
    bad[3] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!convert_density(bad, out, {10'000}, {100}, 1) && out == saved);
    CHECK(!convert_density(input, out, {0}, {100}, 1) && out == saved);
    CHECK(!convert_density(input, out, {10'000}, {0}, 1) && out == saved);
    CHECK(!convert_density(input, out, {10'000}, {100}, 0) && out == saved);
    std::array<float, 257> large{};
    std::array<double, 257> output{};
    CHECK(convert_density(large, output, {1}, {1}, 1).status == Status::capacity);
    CHECK(!depth_densities(-1, 1, {1}, {1}, 1));
    CHECK(!depth_densities(1, 1, {1}, {1}, 0));
    for (int i = 1; i <= 1000; ++i) {
        const auto value = convert_density(input, out, {i * 1000}, {i}, .25);
        CHECK(value && near(value.value.asset_mass, 2 * i) &&
              near(value.value.integrated_asset_mass, 2 * i));
    }
}
void coefficients_test() {
    const HjbCoefficients c{2, .3, .01, 10, .5, .1, .01, 100};
    CHECK(valid_coefficients(c));
    const auto b = rescale_coefficients(c, {100, 10});
    CHECK(b && near(b.value.risk_aversion, .0001) && near(b.value.rho_min, .1));
    CHECK(near(b.value.terminal_penalty, .5) && b.value.eta0 == c.eta0);
    CHECK(!rescale_coefficients(c, {0, 1}));
    CHECK(!rescale_coefficients(c, {1, std::numeric_limits<double>::infinity()}));
    CHECK(!rescale_coefficients(c, {1e308, 1e-308}));
    const auto normal = friction_audit(c, {1}, {2}, {.1});
    CHECK(normal.status == Status::ok && near(normal.eta.used, 3.2) && !normal.eta.bounded);
    const auto floor = friction_audit(c, {0}, {2}, {.1});
    CHECK(floor.status == Status::ok && floor.density.bounded && near(floor.eta.used, 32));
    const auto upper = friction_audit(c, {0}, {1e308}, {.1});
    CHECK(upper.status == Status::ok && upper.eta.used == 100 && upper.eta.bounded);
    CHECK(friction_audit(c, {-1}, {0}, {.1}).status == Status::invalid);
    CHECK(friction_audit(c, {1}, {-1}, {.1}).status == Status::invalid);
    CHECK(friction_audit(c, {1}, {0}, {1e308}).status == Status::overflow);
    CHECK(friction_audit(c, {1}, {0}, {1e-300}).status == Status::overflow);
    for (double money : {.01, 1.0, 100.0, 1e6})
        for (double quantity : {.01, 1.0, 100.0})
            for (double rho : {0.0, .001, 1.0, 1e6}) {
                const auto transformed = rescale_coefficients(c, {money, quantity});
                CHECK(transformed);
                const auto a = friction_audit(c, {rho}, {2}, {.1});
                const auto x =
                    friction_audit(transformed.value, {rho * quantity * quantity / money}, {2},
                                   {.1 * money / quantity});
                CHECK(a.status == Status::ok && x.status == Status::ok);
                CHECK(near(x.eta.used, a.eta.used * money / quantity / quantity));
                CHECK(near(x.risk_coefficient, a.risk_coefficient * money / quantity / quantity));
                CHECK(x.eta.bounded == a.eta.bounded && x.density.bounded == a.density.bounded);
                const double q = 13, v = 3, dt = .7;
                const double cost = (a.eta.used * v * v + a.risk_coefficient * q * q) * dt +
                                    c.terminal_penalty * q * q;
                const double other =
                    (x.eta.used * (v * quantity) * (v * quantity) +
                     x.risk_coefficient * (q * quantity) * (q * quantity)) *
                        dt +
                    transformed.value.terminal_penalty * (q * quantity) * (q * quantity);
                CHECK(near(other, money * cost));
            }
}
void window() {
    const TradingYearSeconds year{5'896'800};
    const VarianceWindowPolicy policy{{1'000'000}, 2, 1e-8};
    // Exact forensic witness: two returns of the July 30 historical run.
    const VarianceWindowEvidence burst{
        1, {1785441596250000000ULL}, {1785441596250000003ULL}, 2, 2.3324242540026605e-8};
    const auto rejected = assess_variance_window({6770.9771183099047}, year, burst, policy);
    CHECK(rejected.status == Status::infeasible &&
          rejected.reason == VarianceWindowReason::insufficient_span);
    CHECK(rejected.span.value == 3 && near(rejected.reconstructed_sigma.value, 6770.9771183099047));
    VarianceWindowEvidence sane{1, {1'000'000'000}, {2'000'000'000}, 10, .04 / year.value};
    CHECK(assess_variance_window({.2}, year, sane, policy));
    CHECK(assess_variance_window({.2}, year, sane, {{1'000'000'001}, 2, 1e-8}).reason ==
          VarianceWindowReason::insufficient_span);
    CHECK(assess_variance_window({.2}, year, sane, {{1'000'000'000}, 2, 1e-8}));
    CHECK(assess_variance_window({2}, year, sane, policy).reason ==
          VarianceWindowReason::inconsistent_sigma);
    auto changed = sane;
    changed.return_count = 1;
    CHECK(assess_variance_window({.2}, year, changed, policy).reason ==
          VarianceWindowReason::insufficient_returns);
    changed = sane;
    changed.squared_log_returns = 0;
    CHECK(assess_variance_window({0}, year, changed, policy));
    CHECK(assess_variance_window({.2}, year, changed, policy).reason ==
          VarianceWindowReason::inconsistent_sigma);
    changed = sane;
    changed.schema = 2;
    CHECK(!assess_variance_window({.2}, year, changed, policy));
    changed = sane;
    changed.begin = changed.end;
    CHECK(!assess_variance_window({.2}, year, changed, policy));
    changed = sane;
    changed.squared_log_returns = -1;
    CHECK(!assess_variance_window({.2}, year, changed, policy));
    CHECK(!assess_variance_window({.2}, {0}, sane, policy));
    CHECK(!assess_variance_window({.2}, year, sane, {{0}, 2, 1e-8}));
    for (double bad :
         {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        CHECK(!assess_variance_window({bad}, year, sane, policy));
        changed = sane;
        changed.squared_log_returns = bad;
        CHECK(!assess_variance_window({.2}, year, changed, policy));
    }
    for (std::uint64_t span : {3ULL, 999999ULL, 1000000ULL, 3750000000ULL}) {
        auto e = sane;
        e.begin = {100};
        e.end = {100 + span};
        e.squared_log_returns = .04 * static_cast<double>(span) * 1e-9 / year.value;
        const auto a = assess_variance_window({.2}, year, e, policy);
        CHECK((a.status == Status::ok) == (span >= policy.minimum_span.value));
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            return 2;
        const std::string group(argv[1]);
        if (group == "sigma")
            sigma();
        else if (group == "density")
            density();
        else if (group == "coefficients")
            coefficients_test();
        else if (group == "window")
            window();
        else
            return 2;
        std::cout << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
