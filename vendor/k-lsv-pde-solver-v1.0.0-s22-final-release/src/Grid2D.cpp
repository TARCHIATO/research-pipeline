#include "klsv/Grid2D.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace klsv {
namespace {

constexpr double kRootTolerance = 32.0 * std::numeric_limits<double>::epsilon();

std::size_t checked_s_nodes(const std::size_t s_nodes, const std::size_t v_nodes) {
    if (v_nodes != 0U && s_nodes > std::numeric_limits<std::size_t>::max() / v_nodes) {
        throw std::length_error{"grid dimensions overflow addressable storage"};
    }
    return s_nodes;
}

template <class Function> double brent_root(Function&& function, double left, double right) {
    double a = left;
    double b = right;
    double c = right;
    double fa = function(a);
    double fb = function(b);
    double fc = fb;
    if (!std::isfinite(fa) || !std::isfinite(fb) || fa * fb > 0.0) {
        throw std::domain_error{"Brent root is not bracketed"};
    }

    double d = b - a;
    double e = d;
    for (int iteration = 0; iteration < 128; ++iteration) {
        if ((fb > 0.0 && fc > 0.0) || (fb < 0.0 && fc < 0.0)) {
            c = a;
            fc = fa;
            d = b - a;
            e = d;
        }
        if (std::abs(fc) < std::abs(fb)) {
            const double old_b = b;
            const double old_fb = fb;
            a = b;
            fa = fb;
            b = c;
            fb = fc;
            c = old_b;
            fc = old_fb;
        }

        const double tolerance =
            2.0 * std::numeric_limits<double>::epsilon() * std::abs(b) + kRootTolerance;
        const double midpoint = 0.5 * (c - b);
        if (std::abs(midpoint) <= tolerance || fb == 0.0) {
            return b;
        }

        if (std::abs(e) >= tolerance && std::abs(fa) > std::abs(fb)) {
            const double ratio = fb / fa;
            double p{};
            double q{};
            if (a == c) {
                p = 2.0 * midpoint * ratio;
                q = 1.0 - ratio;
            } else {
                const double q_ac = fa / fc;
                const double r_bc = fb / fc;
                p = ratio * (2.0 * midpoint * q_ac * (q_ac - r_bc) - (b - a) * (r_bc - 1.0));
                q = (q_ac - 1.0) * (r_bc - 1.0) * (ratio - 1.0);
            }
            if (p > 0.0) {
                q = -q;
            } else {
                p = -p;
            }
            const double previous_e = e;
            e = d;
            if (2.0 * p <
                std::min(3.0 * midpoint * q - std::abs(tolerance * q), std::abs(previous_e * q))) {
                d = p / q;
            } else {
                d = midpoint;
                e = midpoint;
            }
        } else {
            d = midpoint;
            e = midpoint;
        }

        a = b;
        fa = fb;
        b += std::abs(d) > tolerance ? d : std::copysign(tolerance, midpoint);
        fb = function(b);
        if (!std::isfinite(fb)) {
            throw std::runtime_error{"non-finite value during Brent iteration"};
        }
    }
    throw std::runtime_error{"Brent solver did not converge"};
}

std::size_t select_anchor_index(const std::size_t node_count, const double anchor,
                                const double upper_bound) {
    const auto intervals = node_count - 1U;
    const double proportional = static_cast<double>(intervals) * anchor / upper_bound;
    const double desired = 0.50 * proportional + 0.25 * static_cast<double>(intervals);
    const auto rounded = static_cast<std::size_t>(std::llround(desired));
    return std::clamp(rounded, std::size_t{2U}, intervals - 2U);
}

double solve_concentration(const double distance, const std::size_t intervals,
                           const double target_spacing) {
    const auto residual = [=](const double concentration) {
        return distance * std::sinh(concentration / static_cast<double>(intervals)) /
                   std::sinh(concentration) -
               target_spacing;
    };
    double upper = 1.0;
    while (residual(upper) > 0.0 && upper < 64.0) {
        upper *= 2.0;
    }
    return brent_root(residual, 1.0e-8, upper);
}

} // namespace

AxisGrid::AxisGrid(const std::size_t node_count, const double anchor, const double upper_bound)
    : nodes_(node_count), first_(node_count), second_(node_count) {
    if (node_count < 3U || !std::isfinite(anchor) || !std::isfinite(upper_bound) || anchor < 0.0 ||
        upper_bound <= anchor) {
        throw std::invalid_argument{"invalid anchored axis configuration"};
    }
    build_nodes(anchor, upper_bound);
    build_weights();
}

void AxisGrid::build_nodes(const double anchor, const double upper_bound) {
    if (anchor == 0.0) {
        anchor_index_ = 0U;
        const std::size_t intervals = nodes_.size() - 1U;
        const double uniform_spacing = upper_bound / static_cast<double>(intervals);
        const double concentration =
            solve_concentration(upper_bound, intervals, 0.25 * uniform_spacing);
        for (std::size_t i = 0U; i < nodes_.size(); ++i) {
            const double transformed =
                concentration * static_cast<double>(i) / static_cast<double>(intervals);
            nodes_[i] = upper_bound * std::sinh(transformed) / std::sinh(concentration);
        }
    } else {
        anchor_index_ = select_anchor_index(nodes_.size(), anchor, upper_bound);
        const std::size_t left_count = anchor_index_;
        const std::size_t right_count = nodes_.size() - 1U - anchor_index_;
        const double left_uniform = anchor / static_cast<double>(left_count);
        const double right_uniform = (upper_bound - anchor) / static_cast<double>(right_count);
        const double target_spacing = 0.25 * std::min(left_uniform, right_uniform);
        const double left_concentration = solve_concentration(anchor, left_count, target_spacing);
        const double right_concentration =
            solve_concentration(upper_bound - anchor, right_count, target_spacing);

        for (std::size_t i = 0U; i <= anchor_index_; ++i) {
            const double transformed = left_concentration * static_cast<double>(anchor_index_ - i) /
                                       static_cast<double>(left_count);
            nodes_[i] = anchor - anchor * std::sinh(transformed) / std::sinh(left_concentration);
        }
        for (std::size_t i = anchor_index_ + 1U; i < nodes_.size(); ++i) {
            const double transformed = right_concentration *
                                       static_cast<double>(i - anchor_index_) /
                                       static_cast<double>(right_count);
            nodes_[i] = anchor + (upper_bound - anchor) * std::sinh(transformed) /
                                     std::sinh(right_concentration);
        }
    }

    nodes_.front() = 0.0;
    nodes_[anchor_index_] = anchor;
    nodes_.back() = upper_bound;
    for (std::size_t i = 1U; i < nodes_.size(); ++i) {
        const double spacing = nodes_[i] - nodes_[i - 1U];
        const double scale = std::max(1.0, std::abs(nodes_[i]));
        if (!std::isfinite(nodes_[i]) ||
            spacing <= std::numeric_limits<double>::epsilon() * scale) {
            throw std::domain_error{"sinh grid is non-monotone or ill-conditioned"};
        }
    }
}

void AxisGrid::build_weights() {
    for (std::size_t i = 1U; i + 1U < nodes_.size(); ++i) {
        const double lower_step = nodes_[i] - nodes_[i - 1U];
        const double upper_step = nodes_[i + 1U] - nodes_[i];
        const double sum = lower_step + upper_step;
        first_[i] = {-upper_step / (lower_step * sum),
                     (upper_step - lower_step) / (lower_step * upper_step),
                     lower_step / (upper_step * sum)};
        second_[i] = {2.0 / (lower_step * sum), -2.0 / (lower_step * upper_step),
                      2.0 / (upper_step * sum)};
    }
}

Grid2D::Grid2D(const std::size_t s_nodes, const std::size_t v_nodes, const double strike,
               const double s_max, const double initial_variance, const double v_max)
    : s_axis_(checked_s_nodes(s_nodes, v_nodes), strike, s_max),
      v_axis_(v_nodes, initial_variance, v_max), values_(s_nodes * v_nodes, 0.0) {}

} // namespace klsv
