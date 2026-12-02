# Technical Notes

For normalized events $e_n$, reconstruction is $B_{n+1}=F(B_n,e_n)$. Session and feed-sequence admission determine the accepted event prefix. Add, replace, cancel and trade events update price-level aggregates; snapshots must not mix incompatible prefixes. Recovery composes a complete snapshot with its committed journal suffix. Normalization, state mutation and persistence have separate contracts. Bounded and allocation-free behavior applies to documented paths, not every executable. Nasdaq adapters are implementations, not exchange certifications.

## Software contracts

src/, include/, tests/, tools/

CMake 3.15+, C++20, Python 3; POSIX sockets/mmap for runtime tools.

The numerical implementation is retained from the source snapshot. Packaging changes concern directory layout, standalone builds, public API documentation and examples. Missing historical evidence is not reconstructed or relabeled. SIMD and host-specific optimization remain opt-in. See LOCAL_VALIDATION.md for the tested configuration.
