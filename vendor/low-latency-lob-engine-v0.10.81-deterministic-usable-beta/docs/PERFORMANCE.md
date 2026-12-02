# Performance protocol

> Phase 1 note: the checked-in `data/test_100k.pcap` and `data/test_1m.pcap`
> captures predate directory validation and begin with order traffic rather
> than a Stock Directory message. The normalized pipeline correctly
> quarantines them, so they must not be used for post-v0.2.4 throughput claims.
> Regenerate valid benchmark captures in the packet-simulator phase before
> using the commands below.

`performance_capture` consumes the same PCAP path as production replay and
reports CSV fields for packet parse, adapter decode, normalized book update,
publication enqueue, and end-to-end journal cost. Since v0.2.4, decode and book
update are separate stages connected by `NormalizedEvent`; publication remains
nested within an accepted book transition. Journal cost is wall-clock cost per
archived event and includes asynchronous drain.

```sh
cmake -S . -B build-perf -DCMAKE_BUILD_TYPE=Release -DLOB_USE_NATIVE_ARCH=ON
cmake --build build-perf --target performance_capture -j
tools/run_performance_matrix.sh data/test_1m.pcap build-perf perf-native.csv
```

The matrix uses order capacities `100k`, `1m`, and `4m`, and archive batches
`1`, `32`, and `256`. Compare instruction selection with a second build:

```sh
cmake -S . -B build-portable -DCMAKE_BUILD_TYPE=Release -DLOB_USE_NATIVE_ARCH=OFF
cmake --build build-portable --target performance_capture -j
tools/run_performance_matrix.sh data/test_1m.pcap build-portable perf-portable.csv
```

On Linux, collect cache/TLB counters with
`tools/run_cache_profile.sh data/test_1m.pcap build-perf`. For scheduler and
thermal sensitivity, run
`tools/run_jitter_under_load.sh data/test_1m.pcap build-perf 8 20 > jitter.csv`.

For deeper attribution, use `perf record -g --call-graph dwarf` and
`perf report` on Linux, Instruments Time Profiler/System Trace on macOS, or
Intel VTune Hotspots plus Memory Access/Threading analysis on Linux. Record
CPU model, governor, kernel, compiler, commit, capture checksum, pinning,
batch size, p99/p99.9/max, LLC miss rate, and DTLB walk rate for every result.
