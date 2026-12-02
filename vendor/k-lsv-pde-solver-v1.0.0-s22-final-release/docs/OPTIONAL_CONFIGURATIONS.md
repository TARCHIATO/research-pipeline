# Optional Configuration Qualification — Final Review

Host: Apple M2, macOS 15.7.3 arm64, AppleClang 17. All outputs were created in admission. No Git clone, remote or publication was used. Source archives supply optional test dependencies.

This matrix qualifies the named profiles on this host. It does not claim that every option combination or another OS/ISA has been tested. AVX2/AVX-512 cannot run on arm64; configure guards were tested instead of reporting unexecuted vector paths as successful. Fast-math remains an opt-in development profile; passing the declared tests is not cross-compiler numerical equivalence.

| Profile | Scope | Final result |
|---|---|---|
| klsv-openmp | OpenMP, two threads,43 cases + numerical benchmark | Passed |
| klsv-san | ASan + UBSan,43 cases | Passed |
| klsv-docs | Doxygen 1.17 HTML generation with Markdown-math adapter | Passed |
| klsv-avx2-host-guard | AVX2 on arm64: expected configure rejection | Expected host rejection verified |

## Interpretation and dependencies

ASan/UBSan checks used a 32 MiB test stack where required by large fixed-capacity fixtures; checks were not disabled. TSan ran with halt-on-error enabled. The two repaired Kinetic cases each passed 20 Release and 20 TSan repetitions. Full104-case Release and ASan/UBSan suites also passed.

Macro Scale Bridge now bundles GoogleTest 1.17.0 and Google Benchmark 1.9.5 under third_party, with their original licenses. Its full optional profile was rebuilt and retested offline using FETCHCONTENT_FULLY_DISCONNECTED=ON. The library hot path has no dependency on either framework. K-LSV retains its existing bundled GoogleTest 1.14.

OpenMP used the installed arm64 LLVM libomp at /opt/homebrew/opt/libomp/lib/libomp.dylib with OMP_NUM_THREADS=2 and AppleClang's -Xpreprocessor -fopenmp include flags. Other machines must supply a compatible OpenMP runtime when enabling that option. Base serial builds do not need it.

Doxygen originally rejected GitHub dollar-delimited math and then attempted a missing LaTeX toolchain. The input filter now converts delimiters for Doxygen without changing LaTeX equations; HTML uses MathJax. HTML generation passes without a local LaTeX installation. Browser rendering of the external MathJax asset is not an offline-rendering qualification.

Pipeline qualification covers68 selected forecasting/calibration/cost/adaptation cases, not the entire 918-test historical/process campaign. The105 archive-dependent registrations remain disabled pending authentic evidence. Earlier broad-campaign interruption is not relabeled as success.

Qualification benchmark timings may overlap other build jobs and are retained as diagnostics, not controlled cross-profile speedup comparisons. The Python benchmark was run after compilation completed. No CPU pinning/frequency control was applied.
