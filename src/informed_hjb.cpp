#include "research/informed_hjb.hpp"
#include <array>
#include <cmath>
namespace research::informed_hjb {
namespace {
constexpr std::array<double, 12> tanhc{1.0 / 1.0,
                                       -1.0 / 3.0,
                                       2.0 / 15.0,
                                       -17.0 / 315.0,
                                       62.0 / 2835.0,
                                       -1382.0 / 155925.0,
                                       21844.0 / 6081075.0,
                                       -929569.0 / 638512875.0,
                                       6404582.0 / 10854718875.0,
                                       -443861162.0 / 1856156927625.0,
                                       18888466084.0 / 194896477400625.0,
                                       -113927491862.0 / 2900518163668125.0};
constexpr std::array<double, 12> sechc{1.0 / 2.0,
                                       -5.0 / 24.0,
                                       61.0 / 720.0,
                                       -277.0 / 8064.0,
                                       50521.0 / 3628800.0,
                                       -540553.0 / 95800320.0,
                                       199360981.0 / 87178291200.0,
                                       -3878302429.0 / 4184557977600.0,
                                       2404879675441.0 / 6402373705728000.0,
                                       -14814847529501.0 / 97316080327065600.0,
                                       69348874393137901.0 / 1124000727777607680000.0,
                                       -238685140977801337.0 / 9545360026665222144000.0};
constexpr std::array<double, 12> fc{1.0 / 3.0,
                                    -2.0 / 15.0,
                                    17.0 / 315.0,
                                    -62.0 / 2835.0,
                                    1382.0 / 155925.0,
                                    -21844.0 / 6081075.0,
                                    929569.0 / 638512875.0,
                                    -6404582.0 / 10854718875.0,
                                    443861162.0 / 1856156927625.0,
                                    -18888466084.0 / 194896477400625.0,
                                    113927491862.0 / 2900518163668125.0,
                                    -58870668456604.0 / 3698160658676859375.0};
constexpr std::array<double, 12> gc{1.0 / 12.0,
                                    -13.0 / 360.0,
                                    33.0 / 2240.0,
                                    -10841.0 / 1814400.0,
                                    82859.0 / 34214400.0,
                                    -14261063.0 / 14529715200.0,
                                    4161453649.0 / 10461394944000.0,
                                    -516091588657.0 / 3201186852864000.0,
                                    5298822473947.0 / 81096733605888000.0,
                                    -2976479161754569.0 / 112400072777760768000.0,
                                    3329447525474858681.0 / 310224200866619719680000.0,
                                    -97454807424491122817.0 / 22405081173700313088000000.0};
double polynomial(const std::array<double, 12>& values, double z) noexcept {
    double v = values.back();
    for (std::size_t n = values.size() - 1; n > 0; --n)
        v = v * z + values[n - 1];
    return v;
}
} // namespace
Status validate(const Parameters& p, double t) noexcept {
    if (!std::isfinite(p.eta) || !std::isfinite(p.risk) || !std::isfinite(p.terminal) ||
        !std::isfinite(p.drift) || !std::isfinite(t))
        return Status::invalid;
    if (p.eta < 1e-12 || p.eta > 1e12 || p.risk < 0 || p.risk > 1e12 || p.terminal < 0 ||
        p.terminal > 1e12 || std::abs(p.drift) > 1e12 || t < 0 || t > 1e6)
        return Status::invalid;
    return Status::ok;
}
Coefficients solve(const Parameters& p, double t) noexcept {
    Coefficients out{};
    out.status = validate(p, t);
    if (out.status != Status::ok)
        return out;
    if (t == 0) {
        out.a = p.terminal;
        return out;
    }
    const double x = t * std::sqrt(p.risk / (2 * p.eta)), z = p.terminal * t / (2 * p.eta);
    double f1{}, f2{}, f3{}, f4{};
    if (x <= .25) {
        const double square = x * x;
        f1 = polynomial(tanhc, square);
        f2 = polynomial(sechc, square);
        f3 = polynomial(fc, square);
        f4 = polynomial(gc, square);
    } else {
        const double tangent = std::tanh(x), half = std::tanh(x / 2), square = x * x;
        f1 = tangent / x;
        f2 = (2 * half * half / (1 + half * half)) / square;
        f3 = (1 - f1) / square;
        f4 = (f1 - 2 * f2) / square;
    }
    const double denominator = 1 + z * f1;
    out.a = (p.terminal + p.risk * t * f1) / denominator;
    out.b = -p.drift * t * (f1 + z * f2) / denominator;
    out.c = -(p.drift * p.drift * t * t * t / (4 * p.eta)) * (f3 + z * f4) / denominator;
    if (!std::isfinite(out.a) || !std::isfinite(out.b) || !std::isfinite(out.c) || out.a < 0) {
        out = {Status::overflow};
    }
    return out;
}
Evaluation evaluate(const Parameters& p, double t, double q) noexcept {
    Evaluation out{};
    if (!std::isfinite(q) || std::abs(q) > 1e9) {
        out.status = Status::invalid;
        return out;
    }
    out.coefficients = solve(p, t);
    out.status = out.coefficients.status;
    if (out.status != Status::ok)
        return out;
    const auto& c = out.coefficients;
    out.value = (.5 * c.a * q + c.b) * q + c.c;
    out.inventory_gradient = c.a * q + c.b;
    out.unconstrained_sell_rate = out.inventory_gradient / (2 * p.eta);
    out.at_terminal = t == 0;
    out.sell_only_instantaneous =
        !out.at_terminal && ((q > 0 && out.unconstrained_sell_rate >= 0) ||
                             (q == 0 && out.unconstrained_sell_rate == 0));
    if (!std::isfinite(out.value) || !std::isfinite(out.inventory_gradient) ||
        !std::isfinite(out.unconstrained_sell_rate))
        out.status = Status::overflow;
    return out;
}
} // namespace research::informed_hjb
