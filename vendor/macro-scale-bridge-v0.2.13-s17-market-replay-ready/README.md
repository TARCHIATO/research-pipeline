# Microstructure-to-Macro Scale Bridge

## Title & Overview

C++20 rolling statistics mapping kinetic book summaries into directional and volatility diagnostics.

## Mathematical & Algorithmic Formulation

Let $r_i=\log(P_i/P_{i-1})$. Rolling squared-return sums and a bank of dyadic variance horizons support timestamp-aware horizon selection. A standardized discrepancy is compared with a configured noise baseline; the gated directional output is $\mu=|z^*-b|(\rho_{bid}-\rho_{ask})$, and zero when the significance condition fails. Realized volatility is annualized with the configured trading clock before comparison with implied volatility. Sampling-clock and annualization assumptions matter. Bounded SPSC queues require one producer and one consumer and publish slots with release/acquire ordering. These outputs are model diagnostics, not established predictive alpha.

## Architecture & Key Features

src/, include/, tests/, tools/, examples/

This folder is a standalone source distribution. No network service, remote repository or publication is required. See [technical notes](docs/TECHNICAL_NOTES.md).

## Performance & Quantitative Results

Release: **15/15 native CTest smoke cases passed**. The one-million-tick demonstration reported per-call median **125 ns**, p99 **167 ns**, engine-only batched time **103.97 ns/tick**, and two-thread queue pipeline **126.17 ns/tick**. This configuration does not exercise the optional GoogleTest or Google Benchmark targets. Timings do not establish predictive value.

New measurements and test outcomes are recorded in [local validation](docs/LOCAL_VALIDATION.md). Retained historical documentation describes its original scope, not necessarily a reproduced result. Timing is host-dependent; no exchange latency or live-profitability claim is made.

## Build & Usage

CMake 3.20+, C++20. Native smoke tests are self-contained; GoogleTest and Google Benchmark suites are optional.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMSB_NATIVE_ARCH=OFF -DMSB_BUILD_TESTS=OFF -DMSB_BUILD_BENCHMARKS=OFF
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/fmd_benchmark
```

The local validation note records the exact options tested and any disabled archive-dependent tests. An empty test configuration does not constitute a passed full suite.


Benchmark used for the reported measurement:

```sh
./build/fmd_benchmark
```

The optional profiles were qualified on the documented host; see [configuration results](docs/OPTIONAL_CONFIGURATIONS.md). Non-host SIMD was rejected explicitly, not benchmarked.

## Related Work & Documentation

- [Technical notes](docs/TECHNICAL_NOTES.md).
- Related local project: `kinetic-hjb-execution-engine`; this conceptual relationship is not a sibling-directory build dependency.
- [Numerical Accuracy and Model Misspecification in Optimal Execution](docs/NUMERICAL_ACCURACY_AND_MODEL_MISSPECIFICATION.md).
- [TODO: Verify authorship, attribution and third-party redistribution rights before publication]. Existing license notices, where supplied, are preserved.

License: [MIT](LICENSE), copyright (c) 2026 Maximilien Herygers. Existing third-party licenses and notices remain applicable.
