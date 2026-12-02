#include "klsv/CraigSneydSolver.hpp"

#include "klsv/ThomasSolver.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace klsv {
namespace {

KLSVParams validated(KLSVParams params) {
    params.validate();
    return params;
}

struct OperatorRow {
    double lower{};
    double center{};
    double upper{};
    bool used_upwind{};
};

OperatorRow monotone_row(const ThreePointWeights& first, const ThreePointWeights& second,
                         const double lower_step, const double upper_step, const double diffusion,
                         const double drift, const double reaction) noexcept {
    OperatorRow row{diffusion * second.lower + drift * first.lower,
                    diffusion * second.center + drift * first.center + reaction,
                    diffusion * second.upper + drift * first.upper, false};
    const double tolerance = 64.0 * std::numeric_limits<double>::epsilon() *
                             std::max({1.0, std::abs(row.lower), std::abs(row.upper)});
    if (row.lower >= -tolerance && row.upper >= -tolerance) {
        row.lower = std::max(0.0, row.lower);
        row.upper = std::max(0.0, row.upper);
        return row;
    }

    row.lower = diffusion * second.lower;
    row.center = diffusion * second.center + reaction;
    row.upper = diffusion * second.upper;
    if (drift >= 0.0) {
        row.center -= drift / upper_step;
        row.upper += drift / upper_step;
    } else {
        row.lower -= drift / lower_step;
        row.center += drift / lower_step;
    }
    row.used_upwind = true;
    return row;
}

} // namespace

CraigSneydSolver::CraigSneydSolver(KLSVParams params)
    : params_(validated(params)),
      grid_(params_.grid.s_nodes, params_.grid.v_nodes, params_.financial.strike,
            params_.resolved_s_max(), params_.variance.initial_variance, params_.resolved_v_max()),
      evaluation_times_(2U * params_.grid.time_steps + 1U), current_(grid_.size()),
      y0_(grid_.size()), y1_(grid_.size()), y2_(grid_.size()), corrected_(grid_.size()),
      work_(grid_.size()), a0_(grid_.size()), a1_(grid_.size()), a2_(grid_.size()),
      line_diagonal_(grid_.v_size()), line_upper_(line_diagonal_.size()),
      s_lower_(grid_.v_size() * (grid_.s_size() - 2U)), s_diagonal_(s_lower_.size()),
      s_upper_(s_lower_.size()), s_modified_upper_(s_lower_.size()),
      s_inverse_pivot_(s_lower_.size()), s_rhs_(s_lower_.size()), s_solution_(s_lower_.size()),
      v_lower_(grid_.v_size() - 1U), v_modified_upper_(v_lower_.size()),
      v_inverse_pivot_(v_lower_.size()) {
    const double half_step =
        params_.financial.maturity / (2.0 * static_cast<double>(params_.grid.time_steps));
    for (std::size_t half = 0U; half < evaluation_times_.size(); ++half) {
        evaluation_times_[half] =
            std::max(0.0, params_.financial.maturity - static_cast<double>(half) * half_step);
    }
    prepare_v_factorization();
}

void CraigSneydSolver::prepare_v_factorization() {
    const auto& axis = grid_.v_axis();
    const std::size_t unknowns = grid_.v_size() - 1U;
    const double implicit_weight =
        params_.financial.maturity / (2.0 * static_cast<double>(params_.grid.time_steps));
    const double half_reaction = -0.5 * params_.financial.rate;
    const double xi_squared = params_.variance.vol_of_vol * params_.variance.vol_of_vol;
    const double zero_drift = params_.variance.mean_reversion * params_.variance.long_run_variance;
    v_lower_[0U] = 0.0;
    line_diagonal_[0U] =
        1.0 - implicit_weight * (-zero_drift / (axis[1U] - axis[0U]) + half_reaction);
    line_upper_[0U] = -implicit_weight * zero_drift / (axis[1U] - axis[0U]);
    for (std::size_t j = 1U; j < unknowns; ++j) {
        const double v = axis[j];
        const auto row = monotone_row(
            axis.first(j), axis.second(j), v - axis[j - 1U], axis[j + 1U] - v, 0.5 * xi_squared * v,
            params_.variance.mean_reversion * (params_.variance.long_run_variance - v),
            half_reaction);
        v_lower_[j] = -implicit_weight * row.lower;
        line_diagonal_[j] = 1.0 - implicit_weight * row.center;
        line_upper_[j] = -implicit_weight * row.upper;
    }
    const std::size_t last = unknowns - 1U;
    const double last_step = axis[grid_.v_size() - 1U] - axis[grid_.v_size() - 2U];
    const double previous_step = axis[grid_.v_size() - 2U] - axis[grid_.v_size() - 3U];
    const double ratio = last_step / previous_step;
    v_lower_[last] -= ratio * line_upper_[last];
    line_diagonal_[last] += (1.0 + ratio) * line_upper_[last];
    line_upper_[last] = 0.0;
    if (!ThomasSolver::factorize(v_lower_, std::span<const double>{line_diagonal_.data(), unknowns},
                                 std::span<const double>{line_upper_.data(), unknowns},
                                 v_modified_upper_, v_inverse_pivot_)) {
        throw std::domain_error{"v-direction matrix cannot be factorized"};
    }
}

void CraigSneydSolver::prepare(const ILiquiditySurface& surface) {
    local_volatility_ = std::make_unique<LocalVolatilityTable>(grid_.s_axis(), evaluation_times_,
                                                               params_.liquidity, surface);
}

void CraigSneydSolver::initialize_payoff() noexcept {
    const std::size_t strike_index = grid_.s_axis().anchor_index();
    const double left_midpoint =
        0.5 * (grid_.s_axis()[strike_index - 1U] + params_.financial.strike);
    const double right_midpoint =
        0.5 * (params_.financial.strike + grid_.s_axis()[strike_index + 1U]);
    const double positive_width = right_midpoint - params_.financial.strike;
    const double averaged_kink =
        0.5 * positive_width * positive_width / (right_midpoint - left_midpoint);
    for (std::size_t i = 0U; i < grid_.s_size(); ++i) {
        const double payoff = i == strike_index
                                  ? averaged_kink
                                  : std::max(grid_.s_axis()[i] - params_.financial.strike, 0.0);
        for (std::size_t j = 0U; j < grid_.v_size(); ++j) {
            current_[grid_.index(i, j)] = payoff;
        }
    }
    apply_boundaries(current_, 0.0);
}

void CraigSneydSolver::apply_boundaries(AlignedVector<double>& values,
                                        const double tau) const noexcept {
    const std::size_t last_s = grid_.s_size() - 1U;
    const std::size_t last_v = grid_.v_size() - 1U;
    const double upper_s = params_.resolved_s_max() -
                           params_.financial.strike * std::exp(-params_.financial.rate * tau);
    const double last_step = grid_.v_axis()[last_v] - grid_.v_axis()[last_v - 1U];
    const double previous_step = grid_.v_axis()[last_v - 1U] - grid_.v_axis()[last_v - 2U];
    const double ratio = last_step / previous_step;

    for (std::size_t i = 0U; i < grid_.s_size(); ++i) {
        values[grid_.index(i, last_v)] = (1.0 + ratio) * values[grid_.index(i, last_v - 1U)] -
                                         ratio * values[grid_.index(i, last_v - 2U)];
    }
    for (std::size_t j = 0U; j < grid_.v_size(); ++j) {
        values[grid_.index(0U, j)] = 0.0;
        values[grid_.index(last_s, j)] = upper_s;
    }
}

void CraigSneydSolver::apply_operators(const AlignedVector<double>& values,
                                       const std::size_t half_time_index) noexcept {
    std::fill(a0_.begin(), a0_.end(), 0.0);
    std::fill(a1_.begin(), a1_.end(), 0.0);
    std::fill(a2_.begin(), a2_.end(), 0.0);
    std::size_t upwind_switches = 0U;

    const auto& s_axis = grid_.s_axis();
    const auto& v_axis = grid_.v_axis();
    const auto& variance = params_.variance;
    const double half_reaction = -0.5 * params_.financial.rate;

#if defined(KLSV_HAS_OPENMP)
#pragma omp parallel for schedule(static) reduction(+ : upwind_switches)
#endif
    for (std::ptrdiff_t signed_i = 1; signed_i < static_cast<std::ptrdiff_t>(grid_.s_size() - 1U);
         ++signed_i) {
        const auto i = static_cast<std::size_t>(signed_i);
        const double s = s_axis[i];
        const double s_lower_step = s - s_axis[i - 1U];
        const double s_upper_step = s_axis[i + 1U] - s;
        const double sigma = (*local_volatility_)(half_time_index, i);
        for (std::size_t j = 0U; j < grid_.v_size(); ++j) {
            const std::size_t center = grid_.index(i, j);
            const double diffusion = 0.5 * sigma * sigma * v_axis[j] * s * s;
            const auto row =
                monotone_row(s_axis.first(i), s_axis.second(i), s_lower_step, s_upper_step,
                             diffusion, params_.financial.rate * s, half_reaction);
            upwind_switches += static_cast<std::size_t>(row.used_upwind);
            a1_[center] = row.lower * values[grid_.index(i - 1U, j)] + row.center * values[center] +
                          row.upper * values[grid_.index(i + 1U, j)];
        }
    }

#if defined(KLSV_HAS_OPENMP)
#pragma omp parallel for schedule(static) reduction(+ : upwind_switches)
#endif
    for (std::ptrdiff_t signed_i = 1; signed_i < static_cast<std::ptrdiff_t>(grid_.s_size() - 1U);
         ++signed_i) {
        const auto i = static_cast<std::size_t>(signed_i);
        const std::size_t zero = grid_.index(i, 0U);
        const double zero_drift = variance.mean_reversion * variance.long_run_variance;
        const double first_step = v_axis[1U] - v_axis[0U];
        a2_[zero] = zero_drift * (values[grid_.index(i, 1U)] - values[zero]) / first_step +
                    half_reaction * values[zero];

        for (std::size_t j = 1U; j + 1U < grid_.v_size(); ++j) {
            const std::size_t center = grid_.index(i, j);
            const double v = v_axis[j];
            const double lower_step = v - v_axis[j - 1U];
            const double upper_step = v_axis[j + 1U] - v;
            const double diffusion = 0.5 * variance.vol_of_vol * variance.vol_of_vol * v;
            const double drift = variance.mean_reversion * (variance.long_run_variance - v);
            const auto row = monotone_row(v_axis.first(j), v_axis.second(j), lower_step, upper_step,
                                          diffusion, drift, half_reaction);
            upwind_switches += static_cast<std::size_t>(row.used_upwind);
            a2_[center] = row.lower * values[grid_.index(i, j - 1U)] + row.center * values[center] +
                          row.upper * values[grid_.index(i, j + 1U)];
        }
    }

    const double mixed_scale = variance.correlation * variance.vol_of_vol;
    current_upwind_switches_ = upwind_switches;
    if (mixed_scale == 0.0) {
        return;
    }
#if defined(KLSV_HAS_OPENMP)
#pragma omp parallel for schedule(static)
#endif
    for (std::ptrdiff_t signed_i = 1; signed_i < static_cast<std::ptrdiff_t>(grid_.s_size() - 1U);
         ++signed_i) {
        const auto i = static_cast<std::size_t>(signed_i);
        const auto& sw = s_axis.first(i);
        const double coefficient =
            mixed_scale * (*local_volatility_)(half_time_index, i) * s_axis[i];
        const double s_weights[3] = {sw.lower, sw.center, sw.upper};
        for (std::size_t j = 1U; j + 1U < grid_.v_size(); ++j) {
            const auto& vw = v_axis.first(j);
            const double v_weights[3] = {vw.lower, vw.center, vw.upper};
            double derivative = 0.0;
            for (std::size_t s_offset = 0U; s_offset < 3U; ++s_offset) {
                for (std::size_t v_offset = 0U; v_offset < 3U; ++v_offset) {
                    derivative += s_weights[s_offset] * v_weights[v_offset] *
                                  values[grid_.index(i + s_offset - 1U, j + v_offset - 1U)];
                }
            }
            a0_[grid_.index(i, j)] = coefficient * v_axis[j] * derivative;
        }
    }
}

void CraigSneydSolver::solve_s_direction(const AlignedVector<double>& rhs,
                                         AlignedVector<double>& output,
                                         const double implicit_weight,
                                         const std::size_t half_time_index,
                                         const double target_tau) {
    std::copy(rhs.begin(), rhs.end(), output.begin());
    const auto& axis = grid_.s_axis();
    const auto& v_axis = grid_.v_axis();
    const std::size_t unknowns = grid_.s_size() - 2U;
    const double half_reaction = -0.5 * params_.financial.rate;
    const double upper_boundary =
        params_.resolved_s_max() -
        params_.financial.strike * std::exp(-params_.financial.rate * target_tau);

    int failed = 0;
#if defined(KLSV_HAS_OPENMP)
#pragma omp parallel for schedule(static) reduction(| : failed)
#endif
    for (std::ptrdiff_t signed_j = 0; signed_j < static_cast<std::ptrdiff_t>(grid_.v_size());
         ++signed_j) {
        const auto j = static_cast<std::size_t>(signed_j);
        const std::size_t offset = j * unknowns;
        double* const lower_data = s_lower_.data() + offset;
        double* const diagonal_data = s_diagonal_.data() + offset;
        double* const upper_data = s_upper_.data() + offset;
        double* const rhs_data = s_rhs_.data() + offset;
        for (std::size_t k = 0U; k < unknowns; ++k) {
            const std::size_t i = k + 1U;
            const double s = axis[i];
            const double sigma = (*local_volatility_)(half_time_index, i);
            const double diffusion = 0.5 * sigma * sigma * v_axis[j] * s * s;
            const auto row =
                monotone_row(axis.first(i), axis.second(i), s - axis[i - 1U], axis[i + 1U] - s,
                             diffusion, params_.financial.rate * s, half_reaction);
            lower_data[k] = -implicit_weight * row.lower;
            diagonal_data[k] = 1.0 - implicit_weight * row.center;
            upper_data[k] = -implicit_weight * row.upper;
            rhs_data[k] = rhs[grid_.index(i, j)];
        }
        lower_data[0U] = 0.0;
        upper_data[unknowns - 1U] = 0.0;
        rhs_data[unknowns - 1U] +=
            implicit_weight *
            monotone_row(
                axis.first(grid_.s_size() - 2U), axis.second(grid_.s_size() - 2U),
                axis[grid_.s_size() - 2U] - axis[grid_.s_size() - 3U],
                axis[grid_.s_size() - 1U] - axis[grid_.s_size() - 2U],
                0.5 * std::pow((*local_volatility_)(half_time_index, grid_.s_size() - 2U), 2.0) *
                    v_axis[j] * std::pow(axis[grid_.s_size() - 2U], 2.0),
                params_.financial.rate * axis[grid_.s_size() - 2U], half_reaction)
                .upper *
            upper_boundary;

        const auto lower = std::span<const double>{lower_data, unknowns};
        const auto diagonal = std::span<const double>{diagonal_data, unknowns};
        const auto upper = std::span<const double>{upper_data, unknowns};
        auto modified = std::span<double>{s_modified_upper_.data() + offset, unknowns};
        auto inverse = std::span<double>{s_inverse_pivot_.data() + offset, unknowns};
        auto solution = std::span<double>{s_solution_.data() + offset, unknowns};
        if (!ThomasSolver::factorize(lower, diagonal, upper, modified, inverse) ||
            !ThomasSolver::solve_factored(lower, modified, inverse,
                                          std::span<const double>{rhs_data, unknowns}, solution)) {
            failed = 1;
        }
        for (std::size_t k = 0U; k < unknowns; ++k) {
            output[grid_.index(k + 1U, j)] = solution[k];
        }
    }
    if (failed != 0) {
        throw std::runtime_error{"failed to solve S-direction tridiagonal system"};
    }
    apply_boundaries(output, target_tau);
}

void CraigSneydSolver::solve_v_direction(const AlignedVector<double>& rhs,
                                         AlignedVector<double>& output,
                                         const double implicit_weight, const double target_tau) {
    std::copy(rhs.begin(), rhs.end(), output.begin());
    const std::size_t unknowns = grid_.v_size() - 1U;
    static_cast<void>(implicit_weight);
    int failed = 0;
#if defined(KLSV_HAS_OPENMP)
#pragma omp parallel for schedule(static) reduction(| : failed)
#endif
    for (std::ptrdiff_t signed_i = 1; signed_i < static_cast<std::ptrdiff_t>(grid_.s_size() - 1U);
         ++signed_i) {
        const auto i = static_cast<std::size_t>(signed_i);
        const std::size_t base = grid_.index(i, 0U);
        output[base] = rhs[base] * v_inverse_pivot_[0U];
        for (std::size_t j = 1U; j < unknowns; ++j) {
            output[base + j] =
                (rhs[base + j] - v_lower_[j] * output[base + j - 1U]) * v_inverse_pivot_[j];
        }
        for (std::size_t j = unknowns - 1U; j-- > 0U;) {
            output[base + j] -= v_modified_upper_[j] * output[base + j + 1U];
        }
        for (std::size_t j = 0U; j < unknowns; ++j) {
            if (!std::isfinite(output[base + j])) {
                failed = 1;
            }
        }
    }
    if (failed != 0) {
        throw std::runtime_error{"failed to solve v-direction tridiagonal system"};
    }
    apply_boundaries(output, target_tau);
}

void CraigSneydSolver::apply_mixed_difference(const AlignedVector<double>& lhs,
                                              const AlignedVector<double>& rhs,
                                              const std::size_t half_time_index,
                                              AlignedVector<double>& output) noexcept {
    std::fill(output.begin(), output.end(), 0.0);
    const double mixed_scale = params_.variance.correlation * params_.variance.vol_of_vol;
    if (mixed_scale == 0.0) {
        return;
    }
    const auto& s_axis = grid_.s_axis();
    const auto& v_axis = grid_.v_axis();
#if defined(KLSV_HAS_OPENMP)
#pragma omp parallel for schedule(static)
#endif
    for (std::ptrdiff_t signed_i = 1; signed_i < static_cast<std::ptrdiff_t>(grid_.s_size() - 1U);
         ++signed_i) {
        const auto i = static_cast<std::size_t>(signed_i);
        const auto& sw = s_axis.first(i);
        const double s_weights[3] = {sw.lower, sw.center, sw.upper};
        const double coefficient =
            mixed_scale * (*local_volatility_)(half_time_index, i) * s_axis[i];
        for (std::size_t j = 1U; j + 1U < grid_.v_size(); ++j) {
            const auto& vw = v_axis.first(j);
            const double v_weights[3] = {vw.lower, vw.center, vw.upper};
            double derivative = 0.0;
            for (std::size_t s_offset = 0U; s_offset < 3U; ++s_offset) {
                for (std::size_t v_offset = 0U; v_offset < 3U; ++v_offset) {
                    const auto neighbor = grid_.index(i + s_offset - 1U, j + v_offset - 1U);
                    derivative +=
                        s_weights[s_offset] * v_weights[v_offset] * (lhs[neighbor] - rhs[neighbor]);
                }
            }
            output[grid_.index(i, j)] = coefficient * v_axis[j] * derivative;
        }
    }
}

void CraigSneydSolver::rannacher_half_step(const std::size_t half_time_index, const double step,
                                           SolverDiagnostics& diagnostics) {
    const double target_tau = static_cast<double>(half_time_index) * step;
    apply_operators(current_, half_time_index);
    diagnostics.upwind_switches += current_upwind_switches_;
    for (std::size_t index = 0U; index < current_.size(); ++index) {
        y0_[index] = current_[index] + step * (a0_[index] + a1_[index] + a2_[index]);
        work_[index] = y0_[index] - step * a1_[index];
    }
    apply_boundaries(y0_, target_tau);
    solve_s_direction(work_, y1_, step, half_time_index, target_tau);
    for (std::size_t index = 0U; index < current_.size(); ++index) {
        work_[index] = y1_[index] - step * a2_[index];
    }
    solve_v_direction(work_, current_, step, target_tau);
    ++diagnostics.rannacher_half_steps;
}

void CraigSneydSolver::craig_sneyd_step(const std::size_t start_half_index, const double step,
                                        SolverDiagnostics& diagnostics) {
    const std::size_t midpoint_index = start_half_index + 1U;
    const double half_step = 0.5 * step;
    const double target_tau = 0.5 * static_cast<double>(start_half_index + 2U) * step;
    apply_operators(current_, midpoint_index);
    diagnostics.upwind_switches += current_upwind_switches_;

    for (std::size_t index = 0U; index < current_.size(); ++index) {
        y0_[index] = current_[index] + step * (a0_[index] + a1_[index] + a2_[index]);
        work_[index] = y0_[index] - half_step * a1_[index];
    }
    apply_boundaries(y0_, target_tau);
    solve_s_direction(work_, y1_, half_step, midpoint_index, target_tau);
    for (std::size_t index = 0U; index < current_.size(); ++index) {
        work_[index] = y1_[index] - half_step * a2_[index];
    }
    solve_v_direction(work_, y2_, half_step, target_tau);

    apply_mixed_difference(y2_, current_, midpoint_index, work_);
    for (std::size_t index = 0U; index < current_.size(); ++index) {
        corrected_[index] = y0_[index] + half_step * work_[index];
        work_[index] = corrected_[index] - half_step * a1_[index];
    }
    apply_boundaries(corrected_, target_tau);
    solve_s_direction(work_, y1_, half_step, midpoint_index, target_tau);
    for (std::size_t index = 0U; index < current_.size(); ++index) {
        work_[index] = y1_[index] - half_step * a2_[index];
    }
    solve_v_direction(work_, current_, half_step, target_tau);
    ++diagnostics.craig_sneyd_steps;
}

InterpolatedResult CraigSneydSolver::interpolate_result() const noexcept {
    const auto& axis = grid_.s_axis();
    const double spot = params_.financial.spot;
    const auto iterator = std::lower_bound(axis.nodes().begin(), axis.nodes().end(), spot);
    const std::size_t position =
        static_cast<std::size_t>(std::distance(axis.nodes().begin(), iterator));
    const std::size_t start = position < 2U ? 0U : std::min(position - 2U, axis.size() - 4U);
    const std::size_t variance_index = grid_.v_axis().anchor_index();
    InterpolatedResult result{};
    for (std::size_t local = 0U; local < 4U; ++local) {
        const std::size_t node = start + local;
        double denominator = 1.0;
        double other[3]{};
        std::size_t cursor = 0U;
        for (std::size_t candidate = 0U; candidate < 4U; ++candidate) {
            if (candidate == local) {
                continue;
            }
            denominator *= axis[node] - axis[start + candidate];
            other[cursor++] = axis[start + candidate];
        }
        const double a = spot - other[0U];
        const double b = spot - other[1U];
        const double c = spot - other[2U];
        const double value = current_[grid_.index(node, variance_index)];
        result.price += value * (a * b * c) / denominator;
        result.delta += value * (a * b + a * c + b * c) / denominator;
        result.gamma += value * 2.0 * (a + b + c) / denominator;
    }
    return result;
}

SolverResult CraigSneydSolver::solve_backward() {
    if (!is_prepared()) {
        throw std::logic_error{"prepare() must be called before solve_backward()"};
    }
    initialize_payoff();
    SolverDiagnostics diagnostics{};
    diagnostics.global_time_steps = params_.grid.time_steps;
    const double global_step =
        params_.financial.maturity / static_cast<double>(params_.grid.time_steps);
    const double half_step = 0.5 * global_step;

    const auto started = std::chrono::steady_clock::now();
    const std::size_t allocations_before = aligned_allocation_count();
    for (std::size_t half = 1U; half <= 4U; ++half) {
        rannacher_half_step(half, half_step, diagnostics);
    }
    for (std::size_t global = 2U; global < params_.grid.time_steps; ++global) {
        craig_sneyd_step(2U * global, global_step, diagnostics);
    }
    const auto finished = std::chrono::steady_clock::now();
    diagnostics.aligned_allocations_in_time_loop = aligned_allocation_count() - allocations_before;
    diagnostics.execution_time_ms =
        std::chrono::duration<double, std::milli>(finished - started).count();

    diagnostics.most_negative_price = 0.0;
    const double negative_tolerance = -1.0e-12 * params_.financial.strike;
    for (const double value : current_) {
        diagnostics.most_negative_price = std::min(diagnostics.most_negative_price, value);
    }
    diagnostics.has_negative_prices = diagnostics.most_negative_price < negative_tolerance;

    SolverResult result;
    result.point_estimate = interpolate_result();
    result.diagnostics = diagnostics;
    result.grid_values_t0 = current_;
    return result;
}

} // namespace klsv
