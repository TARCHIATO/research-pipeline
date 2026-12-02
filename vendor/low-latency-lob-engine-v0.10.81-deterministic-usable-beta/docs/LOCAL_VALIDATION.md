# Local Validation — 2026-12-01

Release: **131/131 CTest cases passed**. For 10,000 measured iterations and 1,000 warm-up iterations, the book-path benchmark (publication disabled) reported add-at-existing-level mean **353.1 ns**, p99 **3,416 ns**; partial-cancel mean **48.9 ns**, p99 **167 ns**. Default baseline engine storage was **520,093,696 bytes**, a material memory/latency trade-off. These are local method timings, not feed-to-order latency.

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
build/performance_benchmark 10000 1000
```


## Vendored scope

Optional-profile results refer to the independently validated standalone project. The parent pipeline disables dependency test/benchmark targets; the composed build does not claim to rerun those standalone suites.
