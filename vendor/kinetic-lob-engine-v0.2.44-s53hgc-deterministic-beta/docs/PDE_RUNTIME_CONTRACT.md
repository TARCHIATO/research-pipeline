# PDE runtime numerical and ownership contract

## Scope

This document freezes the deterministic PDE runtime implemented after the SPH
density commit. It covers forcing construction, the provisional finite-volume
operator split, positivity handling, mass accounting, acceptance gates,
bounded substepping and pipeline publication.

The LOB ingestion engine is outside this boundary. It remains the sole owner of
market-data acquisition and normalization. The Kinetic pipeline consumes its
canonical records and never mutates ingestion state.

## State and units

The model is one-dimensional over `N = 256` price cells. The coordinate is
price distance, not physical distance.

| Quantity | Symbol | Unit |
|---|---:|---|
| cell spacing | `dx` | ticks |
| time increment | `dt` | seconds |
| density | `rho[i]` | lots / tick |
| velocity | `v[i]` | ticks / second |
| source rate | `S[i]` | lots / (tick second) |
| viscosity | `nu` | ticks squared / second |
| integrated mass | `M` | lots |

The modeled equation is

```text
partial_t rho = S - partial_x(v rho) + nu partial_xx rho.
```

`PdeState`, `PdeForcing` and the solver use fixed-size arrays. No heap
allocation, lock or system call occurs in forcing construction or stepping.

## Feature pressure

The forcing model accepts a committed PDE density and a valid
`FeatureSnapshot`. It computes

```text
softsign(x) = x / (1 + abs(x))
F           = softsign(OFI / Q_ofi)
p           = clip(w_I I + w_F F, -1, 1),
```

where `I` is book imbalance and `OFI` is cumulative order-flow imbalance.
`Q_ofi` is a strictly positive lot scale. Both feature weights are finite and
non-negative.

The pressure source is a configurable model hypothesis. In the current model,
positive pressure injects aggregate density uniformly and negative pressure
removes it uniformly. A zero pressure-mass-rate disables that hypothesis while
retaining directional drift.

## Velocity and source fields

At cell `i`, with clamped endpoint neighbours,

```text
g[i] = (rho[i+1] - rho[i-1]) / (2 rho_scale)

v_raw[i] = G_drift p - G_gradient softsign(g[i])
v[i]     = clip(v_raw[i], -v_max, v_max)

S_pressure = p Qdot_pressure / (N dx)
S_raw[i]   = lambda (rho_target - rho[i]) + S_pressure
S[i]       = clip(S_raw[i], -S_max, S_max).
```

`G_drift`, `G_gradient` and `v_max` are in ticks/second. `lambda` is in
1/second. `rho_target` and `rho_scale` are in lots/tick. `Qdot_pressure` is in
lots/second and `S_max` is in lots/(tick second).

The builder rejects invalid configuration, non-finite or negative density, and
invalid features before changing its output. It reports pressure, maxima,
integrated source rate and cell saturation counts.

## Immutable forcing plan

`PdeForcingExecutionPlan` seals a validated configuration under a nonzero
generation. It precomputes reciprocal density and OFI scales and uniform
pressure normalization outside the hot path. Direct-configuration and planned
evaluation are bitwise-parity tested.

The pipeline accepts only strictly increasing generations. Activation also
requires:

- forcing `dx` exactly matching solver `dx`;
- a valid quantitative acceptance budget;
- a valid bounded-substep policy.

All three objects become active atomically on the pipeline owner thread.

## Operator split

For one accepted step, the solver applies three explicit stages.

### Source

```text
rho_star[i] = rho_n[i] + dt S[i].
```

### Upwind advection

Face velocity is the arithmetic mean of adjacent cell velocities. Face flux
uses first-order upwinding:

```text
v[i+1/2] = 0.5 (v[i] + v[i+1])

F[i+1/2] = v[i+1/2] rho_star[i]     when v[i+1/2] >= 0
           v[i+1/2] rho_star[i+1]   otherwise

rho_adv[i] = rho_star[i]
             - (dt / dx) (F[i+1/2] - F[i-1/2]).
```

Endpoint neighbours are clamped. The signed boundary contribution is retained
in the mass ledger as

```text
M_out = dt (F_right - F_left).
```

### Diffusion

```text
rho_candidate[i] = rho_adv[i]
  + nu dt / dx^2 (rho_adv[i-1] - 2 rho_adv[i] + rho_adv[i+1]).
```

Clamped endpoint neighbours implement a zero-gradient diffusion boundary.

## CFL gate

The single-step solver computes

```text
CFL = max_i(abs(v[i])) dt / dx + 2 nu dt / dx^2.
```

Non-finite CFL or a value above the solver limit rejects the complete step.
No adaptive retry occurs in the single-step solver.

## Positivity contract

Every intermediate source, advection and diffusion value must be finite.
Candidate density below `-positivity_tolerance` is a material negative state
and rejects the step.

Values in `[-positivity_tolerance, 0)` are numerical corrections only. They are
set to zero after recording:

- corrected cell count;
- minimum pre-correction density;
- integrated correction mass `sum(-rho[i]) dx`.

The aggregate correction must remain below the solver truncation-mass limit.
The solver does not silently repair a material negative state.

## Integrated mass ledger

The ledger uses `dx` for every state integral:

```text
M_initial = sum_i rho_initial[i] dx
M_current = sum_i rho_current[i] dx
M_source  = sum_i S[i] dt dx

balance_error = M_initial + M_source - M_out
                + M_correction - M_current.
```

Positive correction mass is added because clipping a small negative value to
zero increases represented mass. Source, boundary outflow and correction are
not published when the solver rejects.

## Quantitative acceptance gate

A solver-successful candidate must also pass `PdeAcceptanceGate`. Its immutable
budget covers:

- maximum CFL;
- maximum integrated positivity correction;
- maximum corrected-cell count;
- finite diagnostics;
- absolute-plus-relative mass-balance residual.

The allowed residual is

```text
epsilon_allowed = epsilon_abs + epsilon_rel M_scale

M_scale = max(M_floor,
              abs(M_initial) + abs(M_source)
              + abs(M_out) + abs(M_correction)).
```

Every failure has a distinct terminal status. The pipeline commits no state
when this gate rejects.

## Deterministic bounded substepping

The bounded stepper computes a conservative macro-step CFL bound from the
configured velocity ceiling:

```text
CFL_bound = v_max dt / dx + 2 nu dt / dx^2

CFL_threshold = min(CFL_solver, CFL_acceptance) safety

n = max(1, ceil(CFL_bound / CFL_threshold)).
```

`safety` is finite in `(0, 1]`. If `n` exceeds `max_substeps`, the request is
rejected before forcing construction. There is no retry loop and no
data-dependent unbounded work.

For each of the exactly `n` substeps:

1. rebuild forcing from the current candidate state and fixed feature snapshot;
2. execute one solver step using `dt / n`;
3. apply the local acceptance gate;
4. advance only the private candidate state.

After all substeps, source, outflow, correction and corrected-cell diagnostics
are aggregated and checked again. Output state, final forcing and macro ledger
are committed together only after aggregate acceptance.

## Pipeline ownership and APIs

`KineticPipeline` owns all mutable PDE runtime state:

- active forcing plan and generation;
- active acceptance budget;
- active substep policy;
- committed PDE state;
- committed forcing;
- committed mass ledger;
- runtime telemetry.

The owner thread may call:

- `advancePde(forcing, dt)` for the preserved explicit-forcing API;
- `advancePdeWithActivePlan(dt)` for one planned transactional step;
- `advancePdeBoundedWithActivePlan(dt)` for a bounded macro-step.

Resynchronization and missing-plan states fail closed. Snapshot or density
publication establishes the PDE density, while subsequent PDE steps evolve a
private interpretation state. No operation writes back into the ingestion LOB.

## Telemetry

Fixed-width saturating counters cover:

- plan activation attempts and every rejection class;
- direct planned attempts, successful commits and forcing/solver/gate failures;
- bounded attempts, commits, rejections and completed substeps;
- limit, forcing, solver, local/aggregate acceptance, resync and no-plan paths;
- velocity and source saturation counts;
- sequenced last direct and bounded result records.

Telemetry mutation is owner-thread-only and does not add atomics to the math
hot path.

## Performance evidence

On the non-isolated arm64 development host, five Release runs of
`bench_pde_runtime` produced approximate median values:

| Path | Median |
|---|---:|
| direct planned step | 7.4 us |
| bounded, one substep | 8.2 us |
| bounded, two substeps | 15.5 us |
| bounded, four substeps | 30.2 us |
| substep-limit rejection | 83 ns |

These figures verify scaling and fast-path shape. Host-noisy tail values are not
deployment gates. Final latency acceptance requires isolated production-class
hardware, fixed affinity, frequency policy and the deployment compiler.

## Deployment gates

Before production enablement:

1. freeze instrument-specific tick, lot and time conversions;
2. calibrate OFI and density scales on replay data without look-ahead;
3. justify pressure-source sign and magnitude per instrument;
4. choose solver and acceptance budgets from adverse replay campaigns;
5. demonstrate zero material negativity and bounded numerical correction;
6. validate mass residuals under boundary-heavy scenarios;
7. measure required-substep distributions and reject-rate tails;
8. run Release, ASan/UBSan and TSan campaigns;
9. run isolated p50/p99/p99.9 latency qualification;
10. keep FNO/DeepONet output observational until deterministic parity and
    fallback gates are defined.

## Known model limitations

- Density is currently a combined one-dimensional field, not separate bid and
  ask fluids.
- OFI is cumulative in the current feature engine and needs an explicit window
  or decay contract before calibrated production use.
- First-order upwinding is robust but numerically diffusive.
- Endpoint advection uses clamped state and records signed boundary flux; a
  venue-specific boundary model is not yet frozen.
- Coefficients and default budgets are engineering defaults, not calibrated
  alpha parameters.
- AVX-512 and neural-operator acceleration are not part of this scalar PDE
  runtime freeze.
