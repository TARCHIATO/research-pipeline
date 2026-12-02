# Local Validation — 2026-12-01

Release: **43/43 GoogleTest-discovered cases passed**. The five-repetition, 200×100×100 Gaussian-liquidity benchmark reported median **89.816292 ms**. The zero-density deterministic-variance example produced call price **9.41265687** versus Black–Scholes **9.41340338**, relative error **0.00007930**. The example reported **zero aligned allocations in the PDE time loop**; this is narrower than a claim about all allocations.

## Environment and interpretation

- CPU: Apple M2.
- Platform: macOS-15.7.3-arm64-arm-64bit.
- C++ toolchain: AppleClang 17; Release, C++20. Native ISA optimizations were disabled where configured.
- Python checks: Python3.12, NumPy 1.26.4 and pytest7.4.4 from the local environment; no environment was installed into the source project.
- No CPU pinning, frequency control or isolated operating system. One diagnostic benchmark invocation per module; repeatability across hosts is not established.
- Synthetic workloads and batch timing must not be interpreted as production tick-to-trade latency, exchange certification or profitability.

## Evidence

See `TESTS.log` and, where applicable, `BENCHMARK.log`. Benchmarks can be rerun using the executable printed below; build directories are excluded by `.gitignore`.

```text
build/klsv_benchmark
```


## Vendored scope

Optional-profile results refer to the independently validated standalone project. The parent pipeline disables dependency test/benchmark targets; the composed build does not claim to rerun those standalone suites.
