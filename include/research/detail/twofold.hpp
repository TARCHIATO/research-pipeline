#pragma once
#include "research/hjb_oracle.hpp"
#include <cmath>
namespace research::hjb_oracle::detail {
using DD = Number;
inline DD normalized(double a, double b) noexcept {
    const double h = a + b, v = h - a;
    return {h, (a - (h - v)) + (b - v)};
}
inline DD add(DD a, DD b) noexcept {
    const auto high = normalized(a.high, b.high), low = normalized(a.low, b.low);
    const auto first = normalized(high.high, high.low + low.high);
    return normalized(first.high, first.low + low.low);
}
inline DD neg(DD a) noexcept {
    return {-a.high, -a.low};
}
inline DD sub(DD a, DD b) noexcept {
    return add(a, neg(b));
}
inline DD mul(DD a, DD b) noexcept {
    const double p = a.high * b.high;
    double e = std::fma(a.high, b.high, -p);
    e += a.high * b.low + a.low * b.high;
    e += a.low * b.low;
    return normalized(p, e);
}
inline DD div(DD a, DD b) noexcept {
    const DD q{a.high / b.high, 0};
    auto remainder = sub(a, mul(b, q));
    const DD correction{remainder.high / b.high, 0};
    remainder = sub(remainder, mul(b, correction));
    return add(add(q, correction), {remainder.high / b.high, 0});
}
inline bool finite(DD a) noexcept {
    return std::isfinite(a.high) && std::isfinite(a.low);
}
inline bool negative(DD a) noexcept {
    return a.high < 0 || (a.high == 0 && a.low < 0);
}
inline bool zero(DD a) noexcept {
    return a.high == 0 && a.low == 0;
}
inline double magnitude(DD a) noexcept {
    return std::abs(a.high) + std::abs(a.low);
}
} // namespace research::hjb_oracle::detail
