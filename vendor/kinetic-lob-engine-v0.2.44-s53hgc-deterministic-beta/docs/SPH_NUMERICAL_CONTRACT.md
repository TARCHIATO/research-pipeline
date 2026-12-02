# SPH density numerical contract

## Discrete domain

The current density model is one-dimensional on the 256-cell circular price
grid. Logical cell `i` represents

```text
x_i = tick_spacing * (origin_tick + i)
```

The circular container only controls physical storage. SPH distances are
computed in logical price order and never wrap from the upper price boundary to
the lower price boundary.

Source mass is visible resting quantity expressed as a non-negative finite
`float`. A negative or non-finite source cell rejects the complete density
evaluation. Caller-visible output remains unchanged on rejection.

## Wendland C2 kernel

For smoothing length `h > 0`, define

```text
q = abs(x_i - x_j) / h
W(x_i - x_j, h) = 3/(4h) * (1 - q/2)^4 * (2q + 1), q < 2
W(x_i - x_j, h) = 0,                         q >= 2
```

This is an even, non-negative, compactly supported one-dimensional kernel. The
factor `3/(4h)` gives unit continuous integral on the real line.

The stencil stores one weight for each non-negative integer cell offset. Its
support radius is `ceil(2h / tick_spacing)`. Configurations whose support is as
wide as the entire grid are rejected because they violate the compact-kernel
execution contract.

## Discrete normalization

Sampling a continuously normalized kernel does not generally produce an exact
unit sum. The raw discrete integral is

```text
I_raw = tick_spacing * (W_0 + 2 * sum_{k=1..R} W_k)
```

When discrete normalization is enabled, every stencil weight is multiplied by
`1 / I_raw`. The normalized infinite-grid stencil therefore satisfies

```text
tick_spacing * (W'_0 + 2 * sum_{k=1..R} W'_k) = 1
```

within floating-point representation error.

## Boundary policies

`Truncate` drops the part of a source kernel falling outside the visible
window. It is useful for measuring open-boundary mass flux but does not conserve
visible source mass.

`RenormalizeSource` computes the visible kernel integral for every active
source:

```text
I_j = tick_spacing * sum_{i in visible support(j)} W'_|i-j|
rho_i += (m_j / I_j) * W'_|i-j|
```

Consequently,

```text
tick_spacing * sum_i rho_i = sum_j m_j
```

up to final `float` representation error. This policy conserves zeroth moment
but a truncated asymmetric kernel may shift first moment. The shift is reported
and must not be hidden.

## Diagnostics

Every accepted conservative evaluation reports:

- source mass and integrated density;
- signed, absolute and relative mass error;
- source and density first moments;
- signed first-moment error;
- active source count;
- geometrically boundary-corrected source count.

All accounting accumulates in `double`. Density cells remain `float` to match
the fixed-width pipeline and SIMD data layout.

## Prepared SoA path

Preparation validates source cells, computes physical positions and folds the
boundary factor `1 / I_j` into an effective mass. It is transactional and
allocation-free. Repeated evaluations can therefore reuse aligned position and
effective-mass arrays without repeating boundary analysis.

The scalar fallback iterates only over sources inside the compact support. The
AVX-512 backend evaluates 16 source contributions per vector and applies the
same smoothing length and stencil normalization scale. FMA reduction order may
differ from the double-accumulating scalar reference, so equality is governed
by the parity gate rather than bitwise identity.

## Parity gate

The parity gate compares all 256 cells and records:

- maximum absolute error and its logical index;
- maximum relative error and its logical index;
- L1 and L2 error norms;
- non-finite and tolerance-violating cell counts;
- integrated-density and first-moment differences.

A cell passes when either its absolute error or relative error is within budget.
The complete field also requires independent mass and first-moment budgets.
Non-finite values always fail.

The current deterministic edge-heavy campaign uses absolute and relative cell
tolerances of `2e-5`, a mass-difference tolerance of `1e-3`, and a first-moment
difference tolerance of `1e-2`.

## Deployment gates

Before selecting the conservative SIMD path in production:

1. pass scalar/prepared parity over empty, impulse, edge, sparse and dense
   deterministic grids;
2. pass randomized replay fixtures with recorded seeds;
3. pass Release, ASan/UBSan and TSan campaigns;
4. compile and execute AVX-512 tests on the exact target CPU class;
5. reject execution when CPUID lacks required AVX-512 and FMA support;
6. record p50, p99 and p999 separately for preparation and evaluation;
7. verify mass and first-moment budgets across all supported smoothing lengths;
8. keep the historical evaluator available only as a differential oracle.

The current development host validates the scalar fallback. It does not by
itself qualify AVX-512 machine code for deployment hardware.

## Pipeline integration contract

The integrated pipeline exposes three explicit density modes:

- `LegacyReference` preserves the historical evaluator for compatibility;
- `ConservativeReference` executes the double-accumulating scalar contract;
- `ConservativePrepared` executes the aligned prepared SoA path.

The typed API is transactional. A candidate density becomes visible to both
the density field and PDE state only after configuration, stencil, preparation,
evaluation and applicable conservation checks pass. Resynchronization state,
invalid configuration, numerical rejection, oracle rejection and parity failure
leave the previously committed field unchanged.

The historical `evaluateDensity(float)` entry point remains available but does
not provide the typed fail-closed result. New production integrations must use a
validated execution plan.

## Differential oracle policy

The prepared path supports three policies:

- `Disabled` avoids all scalar-reference work;
- `Observe` computes and reports parity but commits a valid candidate even when
  the parity budget fails;
- `Enforce` rejects the candidate when any parity component fails.

An oracle is accepted only for `ConservativePrepared`, because comparing the
scalar reference to itself has no diagnostic value. Oracle execution is
allocation-free but approximately doubles density work on the scalar-fallback
development host. It is intended for qualification, canary sampling and
incident diagnosis rather than unconditional low-latency production use.

## Execution plans and generation ownership

`DensityExecutionPlan` is a sealed value containing a copied configuration, a
prebuilt stencil and a nonzero generation. Callers cannot mutate its fields
after construction. The pipeline owner thread is the sole activation writer.

A plan activation succeeds only when:

1. configuration and stencil validation succeeded;
2. generation is nonzero;
3. generation is strictly greater than the active generation.

Invalid, duplicate and regressed generations leave the active plan unchanged.
Calling active evaluation without an active plan fails closed. Plan rotation is
not performed by the ingestion engine and does not require changes to it.

## Grid revision and prepared-state cache

Every effective grid mutation advances a nonzero 64-bit revision. Zero-mass
updates and no-op recentering do not advance it. Revision overflow wraps from
the maximum value to one, preserving zero as the invalid/uninitialized value.

Prepared conservative SoA state is reusable only when both keys match:

```text
cached_plan_generation == active_plan_generation
cached_grid_revision    == current_grid_revision
```

Any book mutation changes the grid revision and forces preparation. Successful
snapshot restoration explicitly invalidates the cache, independently of the
restored grid revision, to prevent an equal-revision collision between two
different grid objects. Failed preparation never overwrites the last valid
cache entry, and that entry remains unusable while either key differs.

The direct configuration API uses generation zero internally and deliberately
bypasses caching. This prevents distinct ephemeral configurations from sharing
prepared state without a stable identity.

Runtime telemetry counts cache hits, misses and bypasses separately. It is
owned by the pipeline thread; cross-thread publication requires a separate
snapshot/publication boundary and must not read this structure concurrently.

## Current arm64 performance evidence

Five Release campaigns with a 192-source edge-spanning grid measured these
worst p50 values on the development host:

```text
plan construction                         0.208 us
direct configuration evaluation          13.042 us
isolated SoA preparation                   5.958 us
isolated scalar-fallback kernel            6.791 us
cached active-plan evaluation              6.875 us
cached candidate plus enforcing oracle    18.834 us
```

These numbers qualify implementation behavior on the current host only. They
are not an AVX-512 production latency commitment.
