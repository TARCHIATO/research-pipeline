#pragma once

#include "klsv/AlignedAllocator.hpp"
#include "klsv/Grid2D.hpp"
#include "klsv/ILiquiditySurface.hpp"
#include "klsv/KLSVParams.hpp"
#include "klsv/LocalVolatilityTable.hpp"
#include "klsv/SolverTypes.hpp"

#include <cstddef>
#include <memory>

namespace klsv {

/** Two-dimensional backward K-LSV solver using Rannacher and Craig-Sneyd ADI. */
class CraigSneydSolver {
  public:
    /** Validates parameters, builds grids and allocates every PDE scratchpad. */
    explicit CraigSneydSolver(KLSVParams params);

    CraigSneydSolver(const CraigSneydSolver&) = delete;
    CraigSneydSolver& operator=(const CraigSneydSolver&) = delete;
    /** Moves an inactive solver instance. */
    CraigSneydSolver(CraigSneydSolver&&) noexcept = default;
    /** Move-assigns an inactive solver instance. */
    CraigSneydSolver& operator=(CraigSneydSolver&&) noexcept = default;

    /** Samples the immutable liquidity input at every required half-time layer. */
    void prepare(const ILiquiditySurface& surface);

    /** Runs the allocation-free time loop and allocates only the returned result. */
    [[nodiscard]] SolverResult solve_backward();

    /** Returns the validated parameter bundle. */
    [[nodiscard]] const KLSVParams& params() const noexcept {
        return params_;
    }
    /** Returns the immutable spatial grid. */
    [[nodiscard]] const Grid2D& grid() const noexcept {
        return grid_;
    }
    /** Reports whether a liquidity surface has been sampled. */
    [[nodiscard]] bool is_prepared() const noexcept {
        return local_volatility_ != nullptr;
    }

  private:
    KLSVParams params_;
    Grid2D grid_;
    std::unique_ptr<LocalVolatilityTable> local_volatility_;
    AlignedVector<double> evaluation_times_;

    AlignedVector<double> current_;
    AlignedVector<double> y0_;
    AlignedVector<double> y1_;
    AlignedVector<double> y2_;
    AlignedVector<double> corrected_;
    AlignedVector<double> work_;
    AlignedVector<double> a0_;
    AlignedVector<double> a1_;
    AlignedVector<double> a2_;

    AlignedVector<double> line_diagonal_;
    AlignedVector<double> line_upper_;
    AlignedVector<double> s_lower_;
    AlignedVector<double> s_diagonal_;
    AlignedVector<double> s_upper_;
    AlignedVector<double> s_modified_upper_;
    AlignedVector<double> s_inverse_pivot_;
    AlignedVector<double> s_rhs_;
    AlignedVector<double> s_solution_;
    AlignedVector<double> v_lower_;
    AlignedVector<double> v_modified_upper_;
    AlignedVector<double> v_inverse_pivot_;
    std::size_t current_upwind_switches_{};

    void prepare_v_factorization();
    void initialize_payoff() noexcept;
    void apply_boundaries(AlignedVector<double>& values, double tau) const noexcept;
    void apply_operators(const AlignedVector<double>& values, std::size_t half_time_index) noexcept;
    void apply_mixed_difference(const AlignedVector<double>& lhs, const AlignedVector<double>& rhs,
                                std::size_t half_time_index,
                                AlignedVector<double>& output) noexcept;
    void solve_s_direction(const AlignedVector<double>& rhs, AlignedVector<double>& output,
                           double implicit_weight, std::size_t half_time_index, double target_tau);
    void solve_v_direction(const AlignedVector<double>& rhs, AlignedVector<double>& output,
                           double implicit_weight, double target_tau);
    void rannacher_half_step(std::size_t half_time_index, double step,
                             SolverDiagnostics& diagnostics);
    void craig_sneyd_step(std::size_t start_half_index, double step,
                          SolverDiagnostics& diagnostics);
    [[nodiscard]] InterpolatedResult interpolate_result() const noexcept;
};

} // namespace klsv
