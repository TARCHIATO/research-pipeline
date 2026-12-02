# Deterministic Limit Order Book Engine

## Title & Overview

C++20 normalized order-book reconstruction, bounded publication, replay and durable recovery.

## Mathematical & Algorithmic Formulation

For normalized events $e_n$, reconstruction is $B_{n+1}=F(B_n,e_n)$. Session and feed-sequence admission determine the accepted event prefix. Add, replace, cancel and trade events update price-level aggregates; snapshots must not mix incompatible prefixes. Recovery composes a complete snapshot with its committed journal suffix. Normalization, state mutation and persistence have separate contracts. Bounded and allocation-free behavior applies to documented paths, not every executable. Nasdaq adapters are implementations, not exchange certifications.

## Architecture & Key Features

src/, include/, tests/, tools/

This folder is a standalone source distribution. No network service, remote repository or publication is required. See [technical notes](docs/TECHNICAL_NOTES.md).

## Performance & Quantitative Results

Release: **131/131 CTest cases passed**. For 10,000 measured iterations and 1,000 warm-up iterations, the book-path benchmark (publication disabled) reported add-at-existing-level mean **353.1 ns**, p99 **3,416 ns**; partial-cancel mean **48.9 ns**, p99 **167 ns**. Default baseline engine storage was **520,093,696 bytes**, a material memory/latency trade-off. These are local method timings, not feed-to-order latency.

New measurements and test outcomes are recorded in [local validation](docs/LOCAL_VALIDATION.md). Retained historical documentation describes its original scope, not necessarily a reproduced result. Timing is host-dependent; no exchange latency or live-profitability claim is made.

## Build & Usage

CMake 3.15+, C++20, Python 3; POSIX sockets/mmap for runtime tools.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLOB_USE_NATIVE_ARCH=OFF
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/lob-sim pcap examples/minimal.dsl build/minimal.pcap
```

The local validation note records the exact options tested and any disabled archive-dependent tests. An empty test configuration does not constitute a passed full suite.


Benchmark used for the reported measurement:

```sh
./build/performance_benchmark 10000 1000
```

The optional profiles were qualified on the documented host; see [configuration results](docs/OPTIONAL_CONFIGURATIONS.md). Non-host SIMD was rejected explicitly, not benchmarked.

## Related Work & Documentation

- [Technical notes](docs/TECHNICAL_NOTES.md).
- Related local project: `kinetic-lob-engine`; this conceptual relationship is not a sibling-directory build dependency.
- [Numerical Accuracy and Model Misspecification in Optimal Execution](docs/NUMERICAL_ACCURACY_AND_MODEL_MISSPECIFICATION.md).
- [TODO: Verify authorship, attribution and third-party redistribution rights before publication]. Existing license notices, where supplied, are preserved.
