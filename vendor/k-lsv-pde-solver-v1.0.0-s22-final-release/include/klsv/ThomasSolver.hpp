#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace klsv {

/** Allocation-free factorization and solution of tridiagonal systems. */
class ThomasSolver {
  public:
    /** Factorizes a tridiagonal matrix into reusable modified coefficients. */
    static bool factorize(std::span<const double> lower, std::span<const double> diagonal,
                          std::span<const double> upper, std::span<double> modified_upper,
                          std::span<double> inverse_pivot) noexcept {
        const std::size_t count = diagonal.size();
        if (count == 0U || lower.size() != count || upper.size() != count ||
            modified_upper.size() != count || inverse_pivot.size() != count) {
            return false;
        }
        const double scale = max_abs(diagonal);
        const double threshold =
            64.0 * std::numeric_limits<double>::epsilon() * std::max(1.0, scale);
        if (!valid_pivot(diagonal[0U], threshold)) {
            return false;
        }
        inverse_pivot[0U] = 1.0 / diagonal[0U];
        modified_upper[0U] = count > 1U ? upper[0U] * inverse_pivot[0U] : 0.0;
        for (std::size_t i = 1U; i < count; ++i) {
            const double pivot = diagonal[i] - lower[i] * modified_upper[i - 1U];
            if (!valid_pivot(pivot, threshold)) {
                return false;
            }
            inverse_pivot[i] = 1.0 / pivot;
            modified_upper[i] = i + 1U < count ? upper[i] * inverse_pivot[i] : 0.0;
        }
        return true;
    }

    /** Solves one right-hand side using a successful prior factorization. */
    static bool solve_factored(std::span<const double> lower,
                               std::span<const double> modified_upper,
                               std::span<const double> inverse_pivot, std::span<const double> rhs,
                               std::span<double> solution) noexcept {
        const std::size_t count = rhs.size();
        if (count == 0U || lower.size() != count || modified_upper.size() != count ||
            inverse_pivot.size() != count || solution.size() != count) {
            return false;
        }
        solution[0U] = rhs[0U] * inverse_pivot[0U];
        for (std::size_t i = 1U; i < count; ++i) {
            solution[i] = (rhs[i] - lower[i] * solution[i - 1U]) * inverse_pivot[i];
        }
        for (std::size_t i = count - 1U; i-- > 0U;) {
            solution[i] -= modified_upper[i] * solution[i + 1U];
        }
        return std::all_of(solution.begin(), solution.end(),
                           [](const double value) { return std::isfinite(value); });
    }

  private:
    static double max_abs(std::span<const double> values) noexcept {
        double result = 0.0;
        for (const double value : values) {
            result = std::max(result, std::abs(value));
        }
        return result;
    }

    static bool valid_pivot(const double pivot, const double threshold) noexcept {
        return std::isfinite(pivot) && std::abs(pivot) > threshold;
    }
};

} // namespace klsv
