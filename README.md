# Causal Quantitative Research and Execution Pipeline

## An auditable quantitative experiment path

C++20 causal datasets, forecasting, cost-aware decisions, simulated execution, risk and reproducibility controls.

## Availability clocks through the research path

A label needs a complete future observation window, but its features must remain those available at decision time. Training membership, model availability and evaluation membership are therefore explicit contracts. Time, units and provenance travel through the experiment with the values they qualify.

```mermaid
flowchart LR
 A[Received observations] --> B[Admission and features]
 B --> C[Forward-label collector]
 C --> D[Mature training rows]
 D --> E[Train-only fit]
 E --> F[Versioned forecast]
 F --> G[Cost-aware target selection]
 G --> H[Risk and intent lifecycle]
 H --> I[Simulated venue and account]
 I --> J[Liquidation-aware evaluation]
```

## Forecast and target models

Observation availability and event timestamps are distinct. A forward label is admitted only after it has matured. The odd forecast uses imbalance/OFI coordinates, zero intercept, train-only RMS scaling and ridge regularization: $\hat\beta=(X^TX/n+\lambda I)^{-1}X^Ty/n$. Restricting the mean to odd coordinates enforces sign symmetry in the declared feature transformation. Residual distributions use physical training rows. Decisions combine predicted monetary gain with inventory/variance and ambiguity penalties and explicit transaction costs. Quantities, prices, ticks and currency conversions have separate contracts. Numerical determinism is not evidence of tradable alpha. The native actor is broader than the market-backtest example.

## Native composition and research components

src/, include/research/, tests/, examples/, tools/, cmake/, vendor/

[Detailed technical notes](docs/TECHNICAL_NOTES.md) document the implementation and model boundaries.

## Causal and dimensional admission

| Quantity | Purpose | Failure addressed by its contract |
| --- | --- | --- |
| Event timestamp | Source event clock | Confusing exchange time and local availability |
| Availability timestamp | Information admitted to a decision | Using a late-arriving quote before receipt |
| Label maturity | Complete forward target | Training on an unfinished or censored future window |
| Model version and availability | Fitted-object identity and lifetime | Applying a model before its training information exists |
| Price, tick and quantity types | Adapter unit interpretation | Mixing price-scale changes with lot-size changes |
| Session and generation | Reset/coherence boundary | Carrying an obsolete feature through a reset |

The four-feature research vector comprises imbalance, spread in ticks, event OFI divided by current depth, and log depth. The odd-mean candidate restricts the mean regression to sign-sensitive imbalance/OFI coordinates, with zero intercept and train-only RMS scaling. Residual distributions still use physical training rows. The design makes sign symmetry inspectable without creating virtual observations.

## Utility and the economic threshold

For terminal quantity q and current quantity q0, the implementation evaluates

$$U(q)=q\mu-a|q|-\frac{1}{2}\gamma vq^2-C(q_0,q).$$

The terms represent forecast monetary change, ambiguity, residual risk and the resolved entry, readjustment, liquidation and borrowing projection. A positive directional prediction alone is insufficient when the utility gain fails to cover these terms.

## Performance & Quantitative Results

**Measurement protocol.** Apple M2, macOS 15.7.3, AppleClang 17, C++20 Release unless stated otherwise. The retained local runs had no CPU pinning or frequency control.

### Synthetic replay performance

| Samples | Mean (ns) | p50 (ns) | p95 (ns) | p99 (ns) | Max (ns) | Counted dynamic allocations |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 100,000 | 518.94 | 541 | 584 | 667 | 18,084 | 0 |

The sampled loop recorded **p99 of 667 ns** and zero allocations counted by the C++ allocation hooks. The maximum was **18,084 ns**. The benchmark covers a synthetic processing loop. The standalone validation records **68 targeted component cases and one isolated epoch process case**. The wider campaign has **105 disabled archive-dependent registrations**. [Runtime output](docs/BENCHMARK.log) · [Validation scope](docs/LOCAL_VALIDATION.md).

### Market replay inputs

The cost-aware and sign-only policies can be replayed over externally supplied market data. The public package includes synthetic validation and the simulation code. Use data with redistribution and usage terms appropriate to your experiment.

## Build & Usage

CMake 3.24+, C++20, Threads, Zlib, Python 3 for selected harnesses. Five source libraries are vendored.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DRP_NATIVE=OFF
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/pipeline_replay --output build/example-run --steps 2000
```

The [local validation record](docs/LOCAL_VALIDATION.md) gives the tested configuration and the scope of its checks.


Benchmark used for the reported measurement:

```sh
./build/pipeline_benchmark
```

The optional profiles were qualified on the documented host; see [configuration results](docs/OPTIONAL_CONFIGURATIONS.md). Non-host SIMD was rejected explicitly, not benchmarked.

## Related Work & Documentation

- [Technical notes](docs/TECHNICAL_NOTES.md).
- Companion project: [microstructure-duration-extension](https://github.com/TARCHIATO/microstructure-duration-extension).
- [Numerical Accuracy and Model Misspecification in Optimal Execution](docs/NUMERICAL_ACCURACY_AND_MODEL_MISSPECIFICATION.md).

License: [MIT](LICENSE), copyright (c) 2026 Maximilien Herygers. Existing third-party licenses and notices remain applicable.
