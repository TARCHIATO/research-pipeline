# Clock calibration control plane

## Scope and ownership

The ingestion engine remains the sole owner of market-data ingestion and of
the producer timestamp embedded in `CanonicalRecord::engine_pub_ts_ns`.
Kinetic never rewrites this timestamp and never calls into ingestion internals.

Kinetic owns the consumer-side clock read, calibration trace, quality gates,
profile publication, lease evaluation and latency accounting. The interface is
therefore limited to two immutable input values:

- the producer sequence used to detect missing or reordered samples;
- the producer publication timestamp expressed in the declared clock domain.

Calibration is a control-plane operation. No allocation, file access, syscall,
wire decoding or profile checksum calculation is allowed in the event hot path.

## Clock-domain contract

`ClockCalibrationContract` declares the producer and consumer domains and the
maximum admissible offset and jitter. Both domains must be known. A profile
from another domain pair is rejected even when its checksum is valid.

Host support is queried explicitly through `HostClockCapabilities`.
Unsupported domains never fall back to another clock. TSC remains disabled
until invariant-TSC, socket synchronization, frequency conversion and power
management have been qualified on each production CPU model.

## Acquisition pipeline

1. `ClockTraceCollector` receives a sequence and producer timestamp.
2. Capacity, non-zero values and sequence monotonicity are checked first.
3. The selected consumer clock is read exactly once for an accepted candidate.
4. The fixed-capacity trace stores the pair without allocation.
5. The quality report checks gaps and timestamp regressions.
6. Median offset and maximum deviation from the median are evaluated against
   the contract.
7. `ClockCalibrationSession::finalize` stages the profile and wire trace, then
   publishes both outputs only after all checks succeed.

The signed convention is:

```text
offset_ns = consumer_ts_ns - producer_ts_ns
adjusted_producer_ts_ns = producer_ts_ns + offset_ns
latency_ns = consumer_ts_ns - adjusted_producer_ts_ns
```

All additions, subtractions and signed magnitudes are overflow checked.

## Wire trace

The calibration trace uses a versioned, fixed-width, little-endian frame. The
decoder requires the exact frame size, validates magic, version, header size,
sample size, count, first/last sequence and payload checksum, and constructs a
temporary trace before replacing caller-visible state.

Malformed frames cannot partially update a profile or live trace.

## Profile publication

`ClockProfilePublisher` has one writer and one or more readers. It uses two
cache-line-separated slots and a monotonic generation token. Readers pin a
slot, confirm that the generation has not changed, copy the profile and unpin
the slot. The writer only modifies the unpublished unpinned slot.

This protocol avoids undefined behaviour from seqlock-style concurrent access
to non-atomic profile fields. A reader never copies a slot being written, and a
writer never waits or blocks. A busy inactive slot rejects publication so the
caller can retry from the control loop.

## Lease states

A consumer may use only `Usable` and `RefreshDue` leases. `RefreshDue` remains
usable until the profile actually expires or breaches maximum age.

The following states are fail-closed:

- `Missing`: no generation has been published;
- `Contended`: a stable generation could not be acquired within the bound;
- `Expired`: the explicit expiry timestamp has passed;
- `Stale`: maximum profile age has been exceeded;
- `ClockRegression`: consumer time predates calibration time;
- `InvalidProfile`: checksum, bounds, domain pair or contract mismatch.

Fail-closed means the event may still be interpreted by the mathematical LOB,
but it cannot contribute to calibrated latency statistics or latency gates.

## Refresh scheduling

`ClockProfileRefreshScheduler` combines four bounds:

- maximum event count between publisher reads;
- maximum elapsed time between publisher reads;
- refresh lead time before explicit expiry;
- refresh lead time before maximum-age breach.

The scheduler owns no clock and performs no publication read. The consumer
supplies an already available timestamp and consults the publisher only when
the scheduler reports that refresh is required. The integrated baseline uses a
512-event cadence, reducing profile publication reads to approximately one per
512 observations while retaining an expiry check on every observation.

## Deployment gates

Before enabling calibrated latency as a production readiness signal:

1. capture traces on the target host and CPU topology;
2. confirm the producer clock-domain declaration independently;
3. run Release, ASan/UBSan and TSan campaigns;
4. verify zero sequence gaps and timestamp regressions;
5. validate offset and jitter budgets over representative sessions;
6. test profile expiry, missed refresh and publisher contention;
7. record p50, p99 and p999 with the production affinity matrix;
8. keep uncalibrated measurements excluded from acceptance gates.

The current implementation does not authorize network mutation, ingestion
control, clock synchronization or modification of the source LOB engine.
