# Local Validation — 2026-12-01

Release: **104/104 CTest cases passed in a serial run**. The synthetic composite pipeline benchmark reported p50 **5,350 ns**, p99 **10,450 ns**; prepared density-field evaluation p50 **201,900 ns**, p99 **292,300 ns**. Two schedule-sensitive concurrency assertions failed in an earlier parallel run under compilation load; the serial pass does not erase that limitation.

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
build/bench_pipeline
```

## Scheduling-sensitive tests

The initial serial/parallel results are retained in the workspace validation logs. A parallel rerun during active compilation failed `clock_profile_publisher` (`valid_reads != 0`) and `leased_profile_rotation` (`maximum_generation > 1`). Both assertions depend on a second thread being scheduled during bounded work. A later serial run passed all 104 tests. No assertion or computational implementation was weakened.

Resolved: explicit test-only progress synchronization,20 repeats per case in Release and TSan; see CONCURRENCY_TEST_STABILITY.md.


## Vendored scope

Optional-profile results refer to the independently validated standalone project. The parent pipeline disables dependency test/benchmark targets; the composed build does not claim to rerun those standalone suites.
