# Signal output runtime contract

## Scope

This document freezes the local runtime boundary implemented by
`SignalPublisher`, `BoundedSignalPublicationQueue` and the signal-delivery API
of `KineticPipeline`. It covers qualified signal publication, bounded SPSC
handoff, backpressure, fault latching, retry, telemetry, quiescent recovery and
shutdown.

This boundary belongs exclusively to the Kinetic interpretation engine. It
does not modify, control or impose synchronization on the ingestion LOB. It is
also not a portable IPC protocol: `PublishedSignalRecord` is a local native
record and must not be mapped between unrelated processes or decoded across
compiler, architecture or endianness boundaries.

## Runtime roles

Exactly three logical roles exist:

| Role | Ownership |
|---|---|
| pipeline owner | event application, pressure projection, signal hysteresis, publication and queue producer calls |
| signal consumer | queue `tryPop` calls and downstream interpretation of valid records |
| supervisor | startup, stop coordination, quiescent inspection and recovery |

The pipeline owner is the single queue producer. The signal consumer is the
single queue consumer. Calling producer APIs from multiple threads or consumer
APIs from multiple threads violates the contract even if external locking is
added.

The supervisor may inspect or reset thread-owned state only after both runtime
threads have stopped. Telemetry references are not synchronization primitives.

## Published record

`PublishedSignalRecord` is:

- exactly 128 bytes;
- aligned to 64 bytes;
- standard-layout and trivially copyable;
- initialized with local magic and schema values;
- protected by a deterministic semantic checksum.

It carries:

- nonzero output epoch;
- monotonic publication sequence;
- source kinetic sequence;
- signal, pressure and OFI plan generations;
- caller-supplied evaluation timestamp;
- regime, score and confidence;
- bounded and raw pressure;
- validity, qualification, clipping and regime-change flags.

Reserved bytes are zero-initialized but are not part of the semantic checksum.
No consumer may infer meaning from them. Native layout, float representation
and byte order are intentionally not a frozen wire ABI.

## Publication preconditions

A record can be published only when all of the following hold:

1. signal deployment readiness is bound to the active signal generation;
2. pressure readiness is bound to the expected pressure generation;
3. pressure readiness is transitively bound to the qualified OFI generation;
4. the latest kinetic sequence is nonzero and strictly newer than the previous
   published kinetic sequence;
5. evaluation time is nonzero and not lower than the previous publication
   time;
6. score, confidence, pressure and raw pressure are finite;
7. confidence lies in `[0, 1]`;
8. the publication sequence has not reached `uint64_t` exhaustion.

The publisher starts in output epoch one. Normal publication never changes the
epoch. Only a successful quiescent delivery recovery advances it, and epoch
exhaustion prevents another recovery.

Generation identity is checked again by `SignalPublisher`; readiness alone is
not accepted as proof.

## Transaction order

`publishPressureSignal(evaluation_timestamp_ns)` executes:

1. publication sequence/time preflight;
2. deployment-ready pressure projection;
3. pressure-signal hysteresis transition;
4. generation and numeric validation;
5. local record construction and checksum;
6. publisher state commit.

Steps 2 and 3 are not entered when sequence/time preflight fails. A corrected
timestamp may therefore retry the same latest event without having consumed a
hysteresis transition.

`publishPressureSignalTo(queue, evaluation_timestamp_ns)` adds a prior sink
preflight:

1. reject a latched queue fault;
2. reject ordinary full-queue backpressure;
3. execute the publication transaction;
4. validate and enqueue the resulting record.

Because only the owner thread produces, a successful capacity check cannot be
invalidated by another producer. The consumer can only release capacity. An
asynchronous consumer-detected corruption can still latch a fault between
preflight and enqueue; this is reported as `EnqueueRejected` and requires
supervised recovery.

## SPSC queue invariants

Queue capacity is a compile-time power of two greater than one. The queue is
fixed-capacity and performs no allocation, lock, syscall, clock read or retry
loop.

Producer acceptance requires:

- queue not faulted;
- valid record checksum and metadata;
- output epoch exactly equal to the queue's active epoch;
- publication sequence exactly equal to the preceding accepted sequence plus
  one;
- kinetic sequence strictly greater than the preceding accepted sequence;
- one free slot.

Consumer acceptance repeats checksum and sequence validation independently.
The second validation detects payload corruption or incorrect publication that
occurs after producer validation.

The generic SPSC ring publishes payload with a release store to its write
position. The consumer acquires that position before reading payload. The
consumer releases its read position after copying payload, and the producer
acquires it before reusing a slot. The shared queue fault latch uses release on
fault/recovery and acquire on observation.

Producer sequence state, consumer sequence state and the shared fault latch
start on separate cache-line-aligned regions. Producer and consumer counters
are written only by their owning thread.

## Backpressure and overflow

There are two intentionally different full-queue paths:

- `KineticPipeline::publishPressureSignalTo` checks `producerReady` first and
  returns `SinkBackpressure`. No signal or publisher state advances and the
  queue remains healthy.
- a direct `tryEnqueue` call made while full returns `FullInvalidated` and
  latches the queue fault. Bypassing the pipeline preflight is treated as an
  owner-contract violation, not as normal flow control.

The queue never overwrites the oldest record, drops the newest record silently,
blocks, sleeps or spins internally. Waiting policy belongs to the runtime owner
outside this component.

## Fault latch

The following conditions latch `faulted = true`:

- direct enqueue while full;
- invalid magic, schema, validity fields, numeric payload or checksum;
- output-epoch mismatch;
- publication-sequence discontinuity;
- kinetic-sequence regression;
- consumer-side validation failure.

Once faulted:

- producer calls return `Faulted`;
- consumer calls return `Faulted` without draining buffered records;
- buffered records are considered untrusted;
- no automatic reset occurs.

This is a fail-closed integrity boundary. Availability never takes precedence
over sequence or payload correctness.

## Retry matrix

| Terminal result | State mutation | Required action |
|---|---|---|
| `Enqueued` | signal, publisher and queue advance | continue |
| `SinkBackpressure` | none in signal/publisher/queue | drain, then retry publication of the same latest event |
| `SinkFaulted` | none for this attempt | stop both sides and enter supervised recovery |
| `PublicationRejected` / time regression | none after preflight | correct caller time and retry |
| `PublicationRejected` / deployment not ready | signal telemetry only | restore qualification; do not publish stale generations |
| `EnqueueRejected` | publisher may already have advanced | stop; the output epoch is compromised |

The event itself has already been applied before a caller invokes publication.
A publication retry must not reprocess that canonical event.

## Quiescent recovery

`recoverQuiescent` is legal only after producer and consumer have both stopped.
Concurrent use is undefined by contract.

An empty recovery seed is `(0, 0)`. A resumed seed requires nonzero,
non-exhausted publication and kinetic sequences. Mixed zero/nonzero seeds and
exhausted seeds are rejected without changing queue state.

`KineticPipeline::recoverSignalDeliveryQueueQuiescent` first verifies that the
publisher epoch can advance. It seeds the queue from the publisher's last
committed publication and kinetic sequences plus the next output epoch, then
advances the publisher to that same epoch. This preserves both the next
publication identity and the recovery boundary.

Successful recovery:

1. discards all buffered records;
2. resets ring positions;
3. seeds producer and consumer sequence and epoch frontiers;
4. clears the fault latch;
5. retains lifetime counters and increments recovery telemetry.

Recovery is an output discontinuity. Any downstream state that depended on
discarded buffered records must be reset or reconstructed under supervisor
control. The first resumed record carries the incremented output epoch, making
the discontinuity visible in-band. The consumer must reject epoch regression
and reset dependent state before accepting a newer epoch. Startup, stop and
the decision to recover remain supervisor-controlled.

## Downstream epoch gate

`SignalEpochGate` is the required consumer-side transition boundary. A fresh
gate accepts only epoch-one publication sequence one. A consumer attaching from
a trusted snapshot must call `seedQuiescent` with the snapshot epoch and exact
publication/kinetic frontier before consuming live records.

Within one epoch, the gate requires exact publication continuity and strictly
increasing kinetic sequence. An invalid record, epoch regression, epoch jump,
publication discontinuity or kinetic regression latches the gate faulted.

The first valid record in exactly the next epoch is not delivered immediately.
The gate stores that one record internally and returns `ResetRequired`.
Additional observations return `ResetPending` and do not replace the retained
record. The consumer must:

1. stop applying signal records;
2. reset or reconstruct every downstream state derived from the prior epoch;
3. call `acknowledgeReset` with the exact pending epoch;
4. apply the accepted record returned by that acknowledgement;
5. resume normal observations.

A missing or mismatched acknowledgement preserves the pending record. The
gate has no allocation, queue access, callback or hidden reset side effect.
Fault recovery and snapshot seeding are legal only while the consumer is
stopped.

`SignalOutputConsumer` combines queue pop and epoch gating into the supported
bounded polling API. It checks gate fault and pending-reset state before
touching the queue. Consequently, once a transition record is retained, later
records remain in queue storage until the exact reset acknowledgement succeeds.

Its terminal results distinguish accepted data, empty polling, reset-required,
reset-pending, queue fault, queue rejection, epoch-gate rejection and reset-
acknowledgement rejection. The acknowledgement result itself returns the
retained transition record as accepted data; callers must apply that returned
record before polling again.

## Telemetry

Pipeline publication telemetry distinguishes:

- published records;
- signal rejection;
- publication rejection by readiness, input, generation, sequence, time,
  numeric validity or sequence exhaustion.

Pipeline delivery telemetry distinguishes:

- successful enqueue;
- ordinary sink backpressure;
- latched sink fault;
- publication rejection;
- unexpected post-publication enqueue rejection.

Queue producer telemetry distinguishes enqueue, overflow invalidation, invalid
record, publication discontinuity, kinetic regression, faulted rejection,
successful recovery and invalid recovery seed. Consumer telemetry independently
tracks pop, empty polling and integrity failures.

The downstream epoch gate independently counts accepted records, reset
transitions, pending observations, integrity faults, acknowledgements and
quiescent seeds.

The integrated output consumer counts poll attempts, accepted records, empty
polls, reset-required and reset-pending results, queue and epoch-gate failures,
acknowledgement outcomes and quiescent seeds. These counters do not replace the
lower-level queue and gate counters; together they preserve the exact terminal
layer responsible for a rejection.

All counters saturate. They are diagnostic and must be read by their owner or
while quiescent.

## Shutdown

A clean shutdown follows this order:

1. prevent new event-to-signal delivery attempts;
2. stop and join the producer owner thread;
3. if the queue is healthy, let the consumer drain all committed records;
4. stop and join the consumer thread;
5. inspect fault state, positions and owner-thread telemetry;
6. destroy or recover the queue only while quiescent.

If faulted, step 3 is skipped because buffered records are untrusted. Shutdown
must not call recovery merely to make shutdown appear clean.

## Latency and allocation contract

The successful producer path performs bounded readiness checks, one pressure
projection, one hysteresis transition, record construction, semantic checksum,
producer-side record verification and one SPSC copy. Work is independent of
queue occupancy except for the constant-time full check.

On the unpinned arm64 development host used for phase 49-E, seven exploratory
runs observed warmed medians near:

- 100 ns for validated enqueue alone;
- 41 ns for pipeline backpressure;
- 470-472 ns for event-to-publication;
- 688-691 ns for event-to-queue delivery;
- 217-220 ns incremental queue-boundary cost.

These values are instrumentation baselines, not deployment acceptance evidence.
Target-host qualification requires affinity, isolated load, fixed power policy,
recorded compiler flags and explicit p50/p99/p999 budgets.

The phase 50-D consumer benchmark preloads records outside each timed region
and separately measures queue pop, integrated acceptance, empty poll, first
epoch transition, reset-pending rejection and exact acknowledgement. Across
seven additional exploratory unpinned arm64 runs, warmed medians were:

- 108 ns for direct validated queue pop;
- 221-273 ns for integrated queue-pop plus epoch-gate acceptance;
- 113-165 ns incremental median for the integrated gate and result boundary;
- 22 ns for an empty integrated poll;
- 291-292 ns for retaining and reporting the first next-epoch record;
- 11 ns for reset-pending rejection before queue access;
- 20 ns for exact reset acknowledgement and retained-record acceptance.

The benchmark uses batches of 32 operations and 500 measured samples per
distribution. Setup, enqueue and recovery are outside their corresponding timed
regions. These results are diagnostic only; the bimodal integrated median
reinforces the requirement for isolated and pinned target-host qualification.

## Deployment gates

Production enablement requires:

1. Release unit and integration campaigns pass.
2. ASan/UBSan and concurrent TSan campaigns pass.
3. Target-host latency evidence satisfies explicit publication, delivery and
   backpressure budgets.
4. Producer and consumer affinity are configured and observed.
5. The runtime proves that only one producer and one consumer call the queue.
6. Shutdown and fault recovery are exercised with deterministic downstream
   reset and epoch acknowledgement.
7. Sequence exhaustion is treated as a stop condition, never wrapped.
8. Any inter-process transport uses a separately specified portable frame and
   does not expose this native record directly.

## Known limitations

- There is no portable signal-output frame or cross-process transport.
- There is no dedicated recovery control record or signal-state snapshot.
- Recovery discards buffered records and requires external downstream reset.
- Queue counters are not atomically snapshot-consistent while runtime is live.
- The queue does not own thread creation, affinity, waiting or shutdown.
- The checksum detects accidental corruption; it is not authentication.
- Local float fields intentionally lose precision from double signal state.

## Change control

Changes to record meaning, publication ordering, generation binding, checksum,
queue sequence rules, fault latching, retry behavior, memory ordering,
quiescent recovery or shutdown are runtime-contract changes. They require new
tests, sanitizer qualification, latency evidence and a new documented version.

A future portable output protocol must use a new versioned encoder/decoder and
must not redefine this native structure as a wire image.
