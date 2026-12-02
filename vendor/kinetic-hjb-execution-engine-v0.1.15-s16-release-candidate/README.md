# Kinetic HJB Execution Engine

## Title & Overview

Header-only C++20 execution-rate control with SPSC state publication, RK4 and an optional exact frozen-coefficient solver.

## Mathematical & Algorithmic Formulation

For $V(t,q)=A(t)q^2/2$ and $\tau=T-t$, $dA/d\tau=2\lambda\sigma_{macro}^2-A^2/(2\eta_{kin})$ with $A(0)=2\Phi$. The signed rate is $v^*=A(T-t)q/(2\eta_{kin})$; positive inventory gives a positive sell rate. Friction is $\eta_{kin}=\mathrm{clamp}(\eta_0(1+\alpha\max(0,\mathrm{tr}\Sigma_{LOB}))/\max(\rho_{LOB},\rho_{min}),\eta_{min},\eta_{max})$. Coefficients are frozen over the remaining horizon at each accepted publication. RK4 is the default; exact integration is valid only for the frozen-coefficient model. Allocation/concurrency contracts apply to documented methods. Discrete lots, cash and participation limits are downstream responsibilities.

## Architecture & Key Features

include/kinetic_hjb/, tests/, examples/, benchmarks/

This folder is a standalone source distribution. No network service, remote repository or publication is required. See [technical notes](docs/TECHNICAL_NOTES.md).

## Performance & Quantitative Results

Release: **11/11 CTest cases passed**; the optional generated-code audit was disabled. At 64 nodes, the benchmark reported RK4 update p50 **833.98 ns** and exact frozen-coefficient update p50 **225.27 ns**. Query p50 **1.31 ns** is a **batched, amortized per-call measurement**, not a separately timed exchange-facing request. Solver comparisons assume identical frozen-coefficient inputs.

New measurements and test outcomes are recorded in [local validation](docs/LOCAL_VALIDATION.md). Retained historical documentation describes its original scope, not necessarily a reproduced result. Timing is host-dependent; no exchange latency or live-profitability claim is made.

## Build & Usage

CMake 3.20+, C++20, Threads. Benchmarks and code-generation audits are optional.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKINETIC_HJB_ENABLE_CODEGEN_AUDIT=OFF -DKINETIC_HJB_BUILD_BENCHMARKS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/examples/kinetic_hjb_example
```

The local validation note records the exact options tested and any disabled archive-dependent tests. An empty test configuration does not constitute a passed full suite.


Benchmark used for the reported measurement:

```sh
./build/benchmarks/kinetic_hjb_benchmark
```

The optional profiles were qualified on the documented host; see [configuration results](docs/OPTIONAL_CONFIGURATIONS.md). Non-host SIMD was rejected explicitly, not benchmarked.

## Related Work & Documentation

- [Technical notes](docs/TECHNICAL_NOTES.md).
- Related local project: `macro-scale-bridge`; this conceptual relationship is not a sibling-directory build dependency.
- [Numerical Accuracy and Model Misspecification in Optimal Execution](docs/NUMERICAL_ACCURACY_AND_MODEL_MISSPECIFICATION.md).
- [TODO: Verify authorship, attribution and third-party redistribution rights before publication]. Existing license notices, where supplied, are preserved.

License: [MIT](LICENSE), copyright (c) 2026 Maximilien Herygers. Existing third-party licenses and notices remain applicable.
