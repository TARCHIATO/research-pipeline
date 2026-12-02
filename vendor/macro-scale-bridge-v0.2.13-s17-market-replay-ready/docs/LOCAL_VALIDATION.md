# Local Validation — 2026-12-01

Release: **15/15 native CTest smoke cases passed**. The one-million-tick demonstration reported per-call median **125 ns**, p99 **167 ns**, engine-only batched time **103.97 ns/tick**, and two-thread queue pipeline **126.17 ns/tick**. This configuration does not exercise the optional GoogleTest or Google Benchmark targets. Timings do not establish predictive value.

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
build/fmd_benchmark
```


## Vendored scope

Optional-profile results refer to the independently validated standalone project. The parent pipeline disables dependency test/benchmark targets; the composed build does not claim to rerun those standalone suites.
