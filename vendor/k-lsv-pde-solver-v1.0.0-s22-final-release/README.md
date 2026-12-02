# Liquidity-Coupled Local Stochastic Volatility PDE Solver

## Title & Overview

C++20 European-option pricing on nonuniform grids with Rannacher smoothing and Craig–Sneyd ADI.

## Mathematical & Algorithmic Formulation

In time to maturity $\tau=T-t$, $\partial_\tau C=(A_0+A_1+A_2)C$. The spot operator contains $\frac12\sigma_{loc}^2vS^2C_{SS}+rSC_S-rC/2$; the variance operator contains $\frac12\xi^2vC_{vv}+\kappa(\bar v-v)C_v-rC/2$; the mixed term is $\rho\xi\sigma_{loc}vS C_{Sv}$. The liquidity coupling is $\sigma_{loc}=\mathrm{clamp}(\sigma_0/(\epsilon+\max(0,I_{LOB})),\sigma_{min},\sigma_{max})$, where $I_{LOB}$ integrates density over a bounded price window. This modeling assumption requires calibration. Preparation samples the immutable surface and allocates workspaces before the time loop. Limiting cases and refinement tests assess discretization error separately from liquidity-model misspecification.

## Architecture & Key Features

src/, include/klsv/, tests/, benchmarks/, examples/

This folder is a standalone source distribution. No network service, remote repository or publication is required. See [technical notes](docs/TECHNICAL_NOTES.md).

## Performance & Quantitative Results

Release: **43/43 GoogleTest-discovered cases passed**. The five-repetition, 200×100×100 Gaussian-liquidity benchmark reported median **89.816292 ms**. The zero-density deterministic-variance example produced call price **9.41265687** versus Black–Scholes **9.41340338**, relative error **0.00007930**. The example reported **zero aligned allocations in the PDE time loop**; this is narrower than a claim about all allocations.

New measurements and test outcomes are recorded in [local validation](docs/LOCAL_VALIDATION.md). Retained historical documentation describes its original scope, not necessarily a reproduced result. Timing is host-dependent; no exchange latency or live-profitability claim is made.

## Build & Usage

CMake 3.21+, C++20. GoogleTest 1.14 is bundled for the full suite. OpenMP, AVX2 and Doxygen are optional.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKLSV_BUILD_TESTS=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/klsv_demo
```

The local validation note records the exact options tested and any disabled archive-dependent tests. An empty test configuration does not constitute a passed full suite.


Benchmark used for the reported measurement:

```sh
./build/klsv_benchmark
```

The optional profiles were qualified on the documented host; see [configuration results](docs/OPTIONAL_CONFIGURATIONS.md). Non-host SIMD was rejected explicitly, not benchmarked.

## Related Work & Documentation

- [Technical notes](docs/TECHNICAL_NOTES.md).
- Related local project: `kinetic-lob-engine`; this conceptual relationship is not a sibling-directory build dependency.
- [Numerical Accuracy and Model Misspecification in Optimal Execution](docs/NUMERICAL_ACCURACY_AND_MODEL_MISSPECIFICATION.md).
- [TODO: Verify authorship, attribution and third-party redistribution rights before publication]. Existing license notices, where supplied, are preserved.
