# Technical Notes

Let $r_i=\log(P_i/P_{i-1})$. Rolling squared-return sums and a bank of dyadic variance horizons support timestamp-aware horizon selection. A standardized discrepancy is compared with a configured noise baseline; the gated directional output is $\mu=|z^*-b|(\rho_{bid}-\rho_{ask})$, and zero when the significance condition fails. Realized volatility is annualized with the configured trading clock before comparison with implied volatility. Sampling-clock and annualization assumptions matter. Bounded SPSC queues require one producer and one consumer and publish slots with release/acquire ordering. These outputs are model diagnostics, not established predictive alpha.

## Software contracts

src/, include/, tests/, tools/, examples/

CMake 3.20+, C++20. Native smoke tests are self-contained; GoogleTest and Google Benchmark suites are optional.

The numerical implementation is retained from the source snapshot. Packaging changes concern directory layout, standalone builds, public API documentation and examples. Missing historical evidence is not reconstructed or relabeled. SIMD and host-specific optimization remain opt-in. See LOCAL_VALIDATION.md for the tested configuration.
