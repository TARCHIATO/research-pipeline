# Non-functional requirements

## Priority order

Correctness and explicit validity are hard gates. Within a correct design, the
project optimizes low latency, low jitter, high throughput, predictable memory,
recoverability, and operational clarity. A faster invalid book is a failed
system.

## Supported environments

- Development: current macOS on Apple Silicon and x86-64 where available.
- Production reference: 64-bit Linux on modern x86-64 server hardware.
- Language: standard C++20 unless a later migration is approved.
- Builds: portable release, production-native release, diagnostics, sanitizers,
  fuzzing, profiling, and benchmarks are distinct presets.

Each release records OS, kernel, CPU, firmware-relevant settings, compiler,
standard library, build flags, configuration, and input artifact checksums.

## Correctness and availability

- All accepted events produce deterministic state independent of optimization
  level and supported platform.
- A state digest from equivalent event history is reproducible.
- Unrecoverable source loss is never published as valid.
- Required live sessions determine readiness independently.
- One session failure is isolated unless the configured output requires an
  atomic multi-session view.
- No single malformed packet causes memory unsafety or unbounded work.

## Performance objectives

The hot path is defined as validated message availability through accepted book
transition and publication enqueue. It excludes recovery I/O, disk flush,
snapshot construction, HTTP, and human-readable logging.

Provisional objectives on the reference production host are:

- zero heap allocation and zero blocking syscall in warmed nominal hot path;
- sustained throughput of at least twice the measured peak rate of the certified
  target feed configuration;
- no input or authoritative publication loss at the certified rate;
- hot-path median at or below 1 microsecond, p99 at or below 5 microseconds, and
  p99.9 at or below 10 microseconds;
- p99.9 no more than ten times the median in an isolated steady-state run;
- bounded queue occupancy with no sustained operation above 75% capacity;
- stable results across repeated runs with methodology and confidence reported.

These are engineering targets, not current claims. Certification requires a
realistic feed, production Linux hardware, CPU isolation, warm-up, sufficient
sample size, and raw result retention. If feed peak data is unavailable, a
documented synthetic envelope is used provisionally and clearly labelled.

## Capacity and memory

Instrument, active-order, level, session, buffer, and queue capacities are
configured and validated before readiness. Capacity limits do not depend on the
numeric magnitude of opaque order IDs. Normal operation performs no emergency
container growth; saturation causes an explicit state transition.

Memory budgets include state, indexes, queues, recovery buffers, journal mapping,
snapshots, and telemetry. Production startup reports reserved and committed
memory and verifies sufficient locked or available memory where configured.

## Durability and recovery

- RPO is zero for records acknowledged as durably committed.
- Uncommitted tail loss after machine failure is permitted only when externally
  reported and excluded from the restored valid boundary.
- Initial restart target is under 30 seconds for the certified capacity and
  retained journal window; later releases may tighten it with measurements.
- Journal and snapshot artifacts are exportable, host-independent, versioned,
  and readable on another supported machine.
- Complete artifacts use SHA-256 or a documented stronger digest; record/batch
  framing uses an appropriate corruption-detection checksum.
- Durability modes and flush cadence are explicit configuration, never inferred.

## Security

Initial control and monitoring endpoints bind to loopback or an explicitly
private interface. Secrets come from protected runtime sources, not example or
committed configuration. Logs and metrics redact secrets. Remote control later
requires TLS, authentication, authorization, request audit, and replay-resistant
mutating operations.

Market-data input is untrusted binary input even on a private network. Parsers
must be bounds-safe and fuzzed.

## Operability

The runtime provides stable JSON events and Prometheus metrics for lifecycle,
validity, input, recovery, state, queues, persistence, publication, resource use,
and latency. Metrics use base units and `_total`, `_seconds`, or `_bytes`
conventions where applicable.

Startup validates configuration and dependencies before becoming ready. Shutdown
reports whether accepted input, journal, publication, and snapshot guarantees
were satisfied. Exit codes distinguish configuration, input, validity,
durability, and internal failures.

## Quality gates

Required gates accumulate by phase:

- warning-free supported compiler builds;
- unit and integration tests with assertions active;
- independent golden protocol fixtures;
- ASan and UBSan on supported development platforms;
- TSan for concurrent control/publication paths;
- parser fuzzing with retained regression corpus;
- crash/torn-write and recovery tests;
- deterministic replay and state digest tests;
- network fault, saturation, soak, and production-like performance tests;
- documentation and schema compatibility review.

No benchmark regression blocks a correctness fix. Performance regressions are
quantified, investigated, and explicitly accepted or corrected before release.
