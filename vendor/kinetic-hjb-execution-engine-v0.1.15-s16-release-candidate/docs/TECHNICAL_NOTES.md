# Technical Notes

For $V(t,q)=A(t)q^2/2$ and $\tau=T-t$, $dA/d\tau=2\lambda\sigma_{macro}^2-A^2/(2\eta_{kin})$ with $A(0)=2\Phi$. The signed rate is $v^*=A(T-t)q/(2\eta_{kin})$; positive inventory gives a positive sell rate. Friction is $\eta_{kin}=\mathrm{clamp}(\eta_0(1+\alpha\max(0,\mathrm{tr}\Sigma_{LOB}))/\max(\rho_{LOB},\rho_{min}),\eta_{min},\eta_{max})$. Coefficients are frozen over the remaining horizon at each accepted publication. RK4 is the default; exact integration is valid only for the frozen-coefficient model. Allocation/concurrency contracts apply to documented methods. Discrete lots, cash and participation limits are downstream responsibilities.

## Software contracts

include/kinetic_hjb/, tests/, examples/, benchmarks/

CMake 3.20+, C++20, Threads. Benchmarks and code-generation audits are optional.

The numerical implementation is retained from the source snapshot. Packaging changes concern directory layout, standalone builds, public API documentation and examples. Missing historical evidence is not reconstructed or relabeled. SIMD and host-specific optimization remain opt-in. See LOCAL_VALIDATION.md for the tested configuration.
