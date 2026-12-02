# Technical Notes

The continuum approximation is $\partial_t\rho+\partial_x(u\rho)=\nu\partial_{xx}\rho+s$. On a fixed 256-cell grid, forcing, advection and diffusion are split; finite-value, CFL, non-negativity and truncation-budget gates admit or reject a candidate. A mass ledger separates source mass, outgoing mass and numerical correction. Density and OFI/pressure features are distinct operators. The continuum approximation is not a literal queue-position model. Bounded substepping constrains numerical work; an invalid candidate must not become published state.

## Software contracts

src/, include/kinetic/, tests/, docs/

CMake 3.20+, C++20; optional POSIX IPC and AVX-512 support.

The numerical implementation is retained from the source snapshot. Packaging changes concern directory layout, standalone builds, public API documentation and examples. Missing historical evidence is not reconstructed or relabeled. SIMD and host-specific optimization remain opt-in. See LOCAL_VALIDATION.md for the tested configuration.
