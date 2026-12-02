# Density runtime scheduling contract

## Scope and ownership

Density scheduling belongs exclusively to the Kinetic interpretation engine.
It does not request changes to the ingestion LOB and does not run on an
ingestion producer thread.

The Kinetic pipeline owner thread is the sole writer of:

- grid revision observations;
- scheduler state;
- active density-plan generation;
- prepared-density cache state;
- density runtime telemetry.

Concurrent readers must consume a separately published snapshot. Directly
reading these owner-thread structures concurrently is outside the contract.

## External time input

The scheduler performs no clock read. `now_ns` is supplied by the caller from a
monotonic consumer-host clock domain. A single timestamp may be reused for all
records in one bounded consumer batch.

Accepted timestamps satisfy

```text
now_ns >= last_accepted_time_ns
```

Equality is valid. A regression is counted once per distinct repeated value and
returns `TimeRegression`. A regressed timestamp cannot activate a plan, restore
a snapshot or acknowledge an evaluation.

If an applied event mutates the grid while its timestamp regresses, the new grid
revision is still marked dirty. The scheduler will not evaluate at the invalid
time, but the work remains pending until a monotonic timestamp arrives.

## Schedule parameters

The fixed schedule contains:

```text
E_max = maximum applied grid revisions between evaluations
T_max = maximum elapsed nanoseconds between evaluations
T_min = minimum spacing between evaluations
```

At least one of `E_max` or `T_max` must be nonzero. When `T_max` is enabled,
`T_min <= T_max` is required. A zero `E_max` disables the event trigger; a zero
`T_max` disables the elapsed-time trigger.

After a successful evaluation at time `t_k`, the next boundaries are

```text
t_earliest = sat_add(t_k, T_min)
t_deadline = sat_add(t_k, T_max), when T_max != 0
```

All deadline arithmetic saturates at `uint64_t` maximum.

## Decision state machine

For a valid nonzero observed grid revision, the scheduler applies this order:

1. reject regressed time;
2. return `Clean` when no revision is pending;
3. return `Due/Initial` before the first required evaluation;
4. return `Throttled` while `now_ns < t_earliest`;
5. return `Due/EventCount` when pending events reach `E_max`;
6. return `Due/ElapsedTime` when `now_ns >= t_deadline`;
7. otherwise return `Waiting`.

Event count has deterministic priority when event and time boundaries become
due simultaneously.

An evaluation is acknowledged only when its committed grid revision equals the
latest observed revision. Failed numerical evaluation, missing plan, parity
rejection or acknowledgement mismatch leaves the scheduler dirty.

## Pipeline integration

Historical non-timestamped APIs remain available and do not implicitly enable
scheduling. Production scheduling uses the timestamped overloads:

```text
processEvent(session, record, now_ns)
activateDensityExecutionPlan(plan, now_ns)
restoreFromSnapshot(snapshot, records, now_ns)
evaluateDensityIfDue(now_ns)
```

Only an event that is applied and changes the visible grid revision increments
the scheduler event count. Duplicate, rejected, hidden outside-window and
resynchronization-suppressed records do not create false density work.

Plan activation and snapshot restoration reset scheduling to an immediate
initial evaluation. This ensures a new mathematical configuration or restored
book state cannot continue publishing a density field produced under the prior
state.

## Consumer pump integration

`pollScheduled(budget, now_ns)` performs at most `budget` control/data dequeues,
using the same supplied timestamp for all accepted data records. After the
bounded batch it performs exactly one scheduler decision when the consumer is
running.

The post-batch decision also runs for an empty poll. Consequently an elapsed-
time deadline can trigger during a quiet market without a dedicated timer on
the event hot path.

No density evaluation occurs while the consumer is stopped or requires
resynchronization. Control records retain priority over market-data records.

## Differential-oracle sampling

`Disabled` never executes the scalar oracle. `Enforce` requires sample interval
one and therefore compares every valid candidate. `Observe` may use interval
`N >= 1`.

For each plan generation, observational samples execute at ordinals

```text
1, 1 + N, 1 + 2N, ...
```

The ordinal advances only after the prepared candidate passes its own
evaluation and mass checks. Rotating to a different plan generation resets the
ordinal, so the first candidate of every generation is sampled.

Sampled cadence greater than one requires a nonzero execution-plan generation.
Ephemeral configuration calls have no stable identity and fail closed when they
request sampled observation.

Skipped observational samples may commit a valid candidate. An enforcing
candidate can commit only after its scalar comparison passes the full parity
budget.

## Runtime telemetry

Fixed-width saturating counters expose:

- observed grid mutations;
- scheduler checks, due and not-due decisions;
- applied and rejected scheduled evaluations;
- acknowledgement failures and time regressions;
- oracle sampling candidates, executions and skips;
- all density terminal statuses and cache outcomes.

Telemetry is diagnostic and does not drive mathematical output. Saturation
prevents wraparound from presenting a decreasing operational counter.

## Current performance evidence

On the arm64 development host, five Release campaigns measured:

```text
historical empty poll                  41-42 ns p50
clean scheduled poll                      83 ns p50
dirty waiting scheduled poll              83 ns p50
event-due batch                  11.792-12.625 us p50
idle time-due evaluation         10.708-12.375 us p50
```

The approximately 41 ns clean-check increment is the current amortized
scheduler overhead. Host-noisy p99 values are not deployment gates. Production
acceptance requires isolated CPUs, fixed frequency policy, target compiler,
target AVX-512 hardware and the project latency campaign gate.

## Deployment gates

Before enabling scheduled density in production:

1. bind the caller timestamp to the calibrated consumer-host monotonic domain;
2. activate a nonzero validated plan generation;
3. select explicit event, time and minimum-spacing budgets per instrument class;
4. verify initial evaluation after plan activation and snapshot restoration;
5. inject timestamp regressions and confirm pending revisions are retained;
6. test idle-market elapsed-time triggering;
7. measure clean, waiting, event-due and time-due distributions independently;
8. keep enforcing oracle interval fixed at one;
9. qualify observational sample cadence against detection-latency requirements;
10. pass Release, ASan/UBSan, TSan and target-hardware latency campaigns.
