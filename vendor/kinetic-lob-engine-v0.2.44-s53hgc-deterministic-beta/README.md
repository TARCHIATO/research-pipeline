# Kinetic Order Book and Signal Engine

## Title & Overview

C++20 bounded density estimation, operator-split evolution and causal feature publication.

## Mathematical & Algorithmic Formulation

The continuum approximation is $\partial_t\rho+\partial_x(u\rho)=\nu\partial_{xx}\rho+s$. On a fixed 256-cell grid, forcing, advection and diffusion are split; finite-value, CFL, non-negativity and truncation-budget gates admit or reject a candidate. A mass ledger separates source mass, outgoing mass and numerical correction. Density and OFI/pressure features are distinct operators. The continuum approximation is not a literal queue-position model. Bounded substepping constrains numerical work; an invalid candidate must not become published state.

## Architecture & Key Features

src/, include/kinetic/, tests/, docs/

This folder is a standalone source distribution. No network service, remote repository or publication is required. See [technical notes](docs/TECHNICAL_NOTES.md).

## Performance & Quantitative Results

Release: **104/104 CTest cases passed in a serial run**. The synthetic composite pipeline benchmark reported p50 **5,350 ns**, p99 **10,450 ns**; prepared density-field evaluation p50 **201,900 ns**, p99 **292,300 ns**. The earlier scheduler-sensitive test failures are now corrected through test-only handshakes/barriers. Each repaired case passed 20 Release and 20 TSan repetitions; the full 104-case suites passed in Release and ASan/UBSan. Engine logic was unchanged.

New measurements and test outcomes are recorded in [local validation](docs/LOCAL_VALIDATION.md). Retained historical documentation describes its original scope, not necessarily a reproduced result. Timing is host-dependent; no exchange latency or live-profitability claim is made.

## Build & Usage

CMake 3.20+, C++20; optional POSIX IPC and AVX-512 support.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKINETIC_ENABLE_AVX512=OFF
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/test_contract
```

The local validation note records the exact options tested and any disabled archive-dependent tests. An empty test configuration does not constitute a passed full suite.


Benchmark used for the reported measurement:

```sh
./build/bench_pipeline
```

The optional profiles were qualified on the documented host; see [configuration results](docs/OPTIONAL_CONFIGURATIONS.md). Non-host SIMD was rejected explicitly, not benchmarked.

## Related Work & Documentation

- [Technical notes](docs/TECHNICAL_NOTES.md).
- Related local project: `macro-scale-bridge`; this conceptual relationship is not a sibling-directory build dependency.
- [Numerical Accuracy and Model Misspecification in Optimal Execution](docs/NUMERICAL_ACCURACY_AND_MODEL_MISSPECIFICATION.md).
- [TODO: Verify authorship, attribution and third-party redistribution rights before publication]. Existing license notices, where supplied, are preserved.
