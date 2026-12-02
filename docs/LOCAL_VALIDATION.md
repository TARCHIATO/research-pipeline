# Local Validation — 2026-12-01

The entire presentation target graph compiled independently. **68/68 targeted component cases passed**, followed by **1/1 isolated native epoch process case** (36.92 s). This is **69 successful targeted checks**, not a passed 918-test campaign. A broad run was intentionally interrupted after a diagnostic timeout; historical archive-dependent registrations are explicitly disabled. The 100,000-sample synthetic pipeline benchmark reported p50 **541 ns**, p99 **667 ns** and **zero counted C++ dynamic allocations in its measured loops**. This is not a full native-market-actor or network latency measurement.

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
build/pipeline_benchmark
```

## Validation scope

The broad CTest campaign was intentionally stopped, not recorded as successful. Its diagnostic 45-second per-test cap timed out `rp_epoch_native_process`; the same case passed alone with a 180-second cap in 36.92 s. The selected 68-case regex is the retained odd-forecast/native-adapter/cost-policy/calibration/explanation suite. Archived-evidence-dependent tests remain disabled. This presentation is not a replacement for the original sealed campaign.

[TODO: Supply and authorize the authentic archives for the 105 disabled tests].

