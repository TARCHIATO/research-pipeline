# Technical Notes

Observation availability and event timestamps are distinct. A forward label is admitted only after it has matured. The odd forecast uses imbalance/OFI coordinates, zero intercept, train-only RMS scaling and ridge regularization: $\hat\beta=(X^TX/n+\lambda I)^{-1}X^Ty/n$. Restricting the mean to odd coordinates enforces sign symmetry in the declared feature transformation. Residual distributions use physical training rows. Decisions combine predicted monetary gain with inventory/variance and ambiguity penalties and explicit transaction costs. Quantities, prices, ticks and currency conversions have separate contracts. Numerical determinism is not evidence of tradable alpha. The native actor is broader than the market-backtest example.

## Software contracts

src/, include/research/, tests/, examples/, tools/, cmake/, vendor/

CMake 3.24+, C++20, Threads, Zlib, Python 3 for selected harnesses. Five source libraries are vendored.

The numerical implementation is retained from the source snapshot. Packaging changes concern directory layout, standalone builds, public API documentation and examples. Missing historical evidence is not reconstructed or relabeled. SIMD and host-specific optimization remain opt-in. See LOCAL_VALIDATION.md for the tested configuration.


## Cost-aware inventory objective

For terminal quantity $q$, current quantity $q_0$, mean change $\mu$, residual second-moment input $v$, ambiguity $a$ and penalty $\gamma$, the implementation evaluates

$$U(q)=q\mu-a|q|-\frac12\gamma vq^2-C(q_0,q).$$

$C$ resolves entry, readjustment, terminal liquidation and short-borrow scenario components in consistent monetary units. The policy checks admissible discrete targets; it is not an unrestricted continuous optimizer or a guarantee of executable prices. Market examples have a separate long-only grid and declared fill assumptions.

