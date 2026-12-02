# Technical Notes

In time to maturity $\tau=T-t$, $\partial_\tau C=(A_0+A_1+A_2)C$. The spot operator contains $\frac12\sigma_{loc}^2vS^2C_{SS}+rSC_S-rC/2$; the variance operator contains $\frac12\xi^2vC_{vv}+\kappa(\bar v-v)C_v-rC/2$; the mixed term is $\rho\xi\sigma_{loc}vS C_{Sv}$. The liquidity coupling is $\sigma_{loc}=\mathrm{clamp}(\sigma_0/(\epsilon+\max(0,I_{LOB})),\sigma_{min},\sigma_{max})$, where $I_{LOB}$ integrates density over a bounded price window. This modeling assumption requires calibration. Preparation samples the immutable surface and allocates workspaces before the time loop. Limiting cases and refinement tests assess discretization error separately from liquidity-model misspecification.

## Software contracts

src/, include/klsv/, tests/, benchmarks/, examples/

CMake 3.21+, C++20. GoogleTest 1.14 for the full suite. OpenMP, AVX2 and Doxygen are optional.

The numerical implementation is retained from the source snapshot. Packaging changes concern directory layout, standalone builds, public API documentation and examples. Missing historical evidence is not reconstructed or relabeled. SIMD and host-specific optimization remain opt-in. See LOCAL_VALIDATION.md for the tested configuration.
