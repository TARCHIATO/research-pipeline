# Local Validation — 2026-12-01

Release: **11/11 CTest cases passed**; the optional generated-code audit was disabled. At 64 nodes, the benchmark reported RK4 update p50 **833.98 ns** and exact frozen-coefficient update p50 **225.27 ns**. Query p50 **1.31 ns** is a **batched, amortized per-call measurement**, not a separately timed exchange-facing request. Solver comparisons assume identical frozen-coefficient inputs.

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
build/benchmarks/kinetic_hjb_benchmark
```


## Vendored scope

Optional-profile results refer to the independently validated standalone project. The parent pipeline disables dependency test/benchmark targets; the composed build does not claim to rerun those standalone suites.
