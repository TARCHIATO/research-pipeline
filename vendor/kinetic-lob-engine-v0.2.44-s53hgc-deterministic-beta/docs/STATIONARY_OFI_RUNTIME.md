# Stationary OFI runtime contract

## Scope

This document freezes the bounded order-flow-imbalance feature implemented by
`DecayedOfiAccumulator`, `FeatureEngine` and `KineticPipeline`. The feature is
an interpretation-layer state. It never changes the ingestion LOB, canonical
records, journal ownership or recovery policy.

The contract covers units, decay mathematics, plan activation, event ordering,
snapshot restoration, failure behavior, telemetry and deployment gates. It is
not a claim that one half-life or clipping level is optimal for every
instrument.

## State and units

| Quantity | Symbol | Unit |
|---|---:|---|
| caller timestamp | `t` | monotonic nanoseconds |
| half-life | `H` | nanoseconds |
| visible quantity change | `delta_q` | lots |
| signed flow increment | `u` | lots |
| stationary OFI | `O` | lots |
| clipping level | `C` | lots |
| Bid/Ask depth | `D_bid`, `D_ask` | lots |

The runtime never reads a clock internally. The owner supplies `t`; all timed
operations for one pipeline must use the same monotonic clock domain.
`receive_ts_ns` and `engine_pub_ts_ns` remain provenance fields and are not
silently substituted for owner time.

## Event contribution

For an applied visible order mutation,

```text
delta_q = quantity_after - quantity_before

s = +1 for Bid
    -1 for Ask

u = s delta_q.
```

Adds therefore contribute positively on Bid and negatively on Ask. Cancels,
deletes and executions have the opposite effect because `delta_q` is negative.
The sign comes from the canonical side, not from an inferred book direction.

Only prices represented by the active circular grid contribute to depth or
flow. An applied event outside that window advances decay with `u = 0`.

## Exact half-life recurrence

For accepted event `k`,

```text
delta_t = t_k - t_(k-1)
alpha   = exp(-ln(2) delta_t / H)

O_k = clip(alpha O_(k-1) + u_k, -C, C).
```

Consequently, with no new flow,

```text
O(t + H) = O(t) / 2.
```

Equal timestamps are legal and yield `alpha = 1`. A timestamp lower than the
last accepted timestamp is a regression and must not modify committed state.
Clipping applies symmetrically to the resulting accumulator, not to the event
increment alone.

The active implementation evaluates the exponential in double precision,
keeps depth and OFI in double precision, and converts the published
`FeatureSnapshot` fields to float. Every published float must remain finite.

## Immutable plan

`DecayedOfiPlan` contains:

- strictly positive `half_life_ns`;
- finite, strictly positive `max_abs_ofi_lots`;
- a nonzero generation;
- precomputed `ln(2) / H`.

Plan construction occurs outside the hot path. Activation accepts only a valid
plan with a generation strictly greater than the active generation and a
timestamp compatible with both the feature clock and pipeline scheduler clock.

Successful activation is owner-thread only. It:

- installs the complete plan atomically;
- resets stationary OFI to zero;
- retains current Bid and Ask depth;
- establishes the activation timestamp as the new decay origin.

Invalid, stale or time-regressed activation preserves the previous plan,
generation, timestamp, depth and OFI.

## Legacy versus stationary mode

With no active plan, the historical API is retained:

```text
O_k = O_(k-1) + u_k.
```

It has no decay and no clipping. Existing untimed callers therefore preserve
their previous behavior.

Once a stationary plan is active, the untimed pipeline overload fails closed
with `ProcessStatus::TimestampRequired`. This rejection happens before sequence
observation and before shadow-book, grid or feature mutation. A caller may
retry the same canonical record through the timestamped overload.

## Pre-mutation time gate

For a timestamped event, the pipeline validates in this order:

1. validate the canonical record;
2. verify feature-clock monotonicity;
3. verify density-scheduler clock monotonicity;
4. classify the session and sequence;
5. apply the shadow-book mutation;
6. apply the circular-grid delta;
7. update depth and stationary OFI;
8. notify the density scheduler of the resulting grid revision.

A failure at steps 2 or 3 returns `ProcessStatus::TimeRegression` before the
sequence analyzer observes the record. Shadow state, grid revision, feature
state and sequence frontier remain unchanged, making an exact retry possible.

The scheduler and OFI feature share caller time but retain separate state. A
timestamped event outside the visible grid advances both accepted clock
frontiers even when it creates no new grid revision.

## Depth and imbalance

For visible accepted mutations,

```text
D_side = max(0, D_side + delta_q)

I = (D_bid - D_ask) / (D_bid + D_ask),  when total depth > 0
    0,                                  otherwise.
```

Depth and stationary OFI update as one feature operation. Undefined sides are
rejected by the canonical/shadow contracts and cannot be published as valid
features.

## Idle observation

`features(now_ns)` advances stationary OFI with `u = 0`, then returns the
snapshot. It is the only supported way to obtain time-decayed OFI during an
event-idle interval.

An idle timestamp regression returns a snapshot with `valid = false` and does
not modify the last accepted timestamp or value. The const `features()`
accessor is observational only and never advances time.

## Snapshot and recovery semantics

Snapshot Add records describe standing inventory, not newly arrived flow.
During restore they seed only:

- shadow orders;
- circular-grid mass;
- Bid/Ask visible depth.

They never contribute to OFI. A timestamped restore with an active plan:

1. validates both clock frontiers before constructing candidate state;
2. preserves the active plan and generation;
3. resets OFI to zero at `now_ns`;
4. seeds depth without flow;
5. resets density scheduling against the restored grid revision;
6. publishes shadow, grid, features, density, PDE state and sequence frontier
   only after every record and density cell passes validation.

An untimed restore is rejected while a stationary plan is active. Invalid
inventory, duplicate orders, invalid density or time regression preserves all
live runtime state.

## Published feature metadata

`FeatureSnapshot` publishes:

- `bid_depth`, `ask_depth` and normalized `imbalance`;
- current `ofi`;
- `ofi_plan_generation`;
- `ofi_timestamp_ns`;
- `ofi_stationary`;
- aggregate `valid`.

Downstream signal and PDE modules must reject an invalid snapshot. Consumers
must use generation and mode metadata when comparing features across plan
rotation or recovery boundaries.

## Telemetry

Owner-thread saturating counters expose:

- plan activation attempts, successes, invalid plans, stale generations and
  time regressions;
- timestamped event checks and event-time regressions;
- untimed event rejection after stationary activation;
- idle-decay checks and rejections;
- snapshot attempts, successful commits, rejections and time regressions.

Density-scheduler time regressions remain in density telemetry. Counters are
diagnostic state, not synchronization primitives, and are not written by the
ingestion engine.

## Complexity and allocation contract

Plan activation and snapshot restore are control/recovery paths. Per-event OFI
work is constant:

- two monotonic comparisons before mutation;
- one quantity delta and side sign;
- one exponential;
- one fused recurrence conceptually, followed by symmetric clamp;
- fixed-width counter updates only on selected paths.

There is no heap allocation, lock, syscall, clock read or unbounded loop in the
feature update. The shadow oracle currently has its own fixed-capacity linear
lookup cost; OFI benchmark campaigns must hold live order cardinality constant
when isolating feature overhead.

## Latency baseline

`bench_stationary_ofi` reports batched per-event distributions for:

- direct `DecayedOfiAccumulator::observe`;
- legacy cumulative pipeline processing;
- timestamped stationary pipeline processing;
- median stationary-minus-legacy pipeline delta.

On the unpinned arm64 development host used for phase 42-A, seven exploratory
runs observed direct decay medians of approximately 14-22 ns/event and
stationary pipeline median overhead of approximately 35-49 ns/event. These
figures establish instrumentation and order of magnitude only. Host scheduling
created materially noisy p99/p999 results.

## Deployment gates

Production enablement requires all of the following:

1. Release unit and integration tests pass.
2. ASan/UBSan and targeted TSan campaigns pass.
3. The benchmark runs on the target CPU with owner-thread affinity, fixed power
   policy, isolated load and recorded compiler flags.
4. p50, p99 and p999 budgets are defined externally for the target venue and
   hardware; an unpinned development run cannot satisfy this gate.
5. Replay parity confirms identical state for identical records, timestamps
   and plan generations.
6. Time-regression, missing-timestamp, stale-plan and snapshot-failure tests
   demonstrate pre-mutation rejection.
7. Downstream PDE and signal consumers validate `FeatureSnapshot::valid`, mode
   and plan generation.

## Known limitations

- `std::exp` latency and exact last-bit results are standard-library and target
  dependent; cross-host bitwise OFI parity is not promised.
- The half-life is global to one active pipeline plan, not adaptive per regime.
- Grid visibility bounds feature contribution; moving-window policy therefore
  changes the interpreted flow universe.
- Stationary OFI is a bounded scalar sufficient statistic, not a replacement
  for level-wise queue imbalance or a calibrated predictive model.
- There is no lookup-table or polynomial exponential approximation. Any future
  approximation requires an explicit error budget, scalar oracle and separate
  generation before production activation.

## Change control

Changes to sign convention, timestamp domain, half-life equation, clipping
location, snapshot neutrality, plan-generation ordering or pre-mutation failure
behavior are contract changes. They require new parity tests, replay fixtures,
latency qualification and a new documented version.
