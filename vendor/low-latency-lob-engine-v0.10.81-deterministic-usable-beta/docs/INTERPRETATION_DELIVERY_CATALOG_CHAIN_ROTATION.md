# Interpretation-delivery chain-aware segment rotation

Version 0.10.69 introduces the pure copy-on-write plan required for ordinary
segment rotation inside an active catalog epoch.

## Why a separate plan is required

Generation-qualified catalog paths make catalog artifacts immutable. A normal
segment rotation seals the observed active descriptor, appends an empty active
successor, increments the catalog generation, and changes the catalog digest.
The active descriptor embedded in the chain must therefore advance in the
same transaction. Reusing the standalone catalog rotation would either
overwrite a generation-qualified artifact or leave chain authority stale.

## Plan

The planner accepts only a complete selected chain authority whose active
catalog has spare descriptor capacity. It then:

1. replaces the published active prefix with its exact observed descriptor and
   marks it sealed;
2. appends one empty active successor linked by segment content digest;
3. increments the active catalog generation;
4. increments the chain generation and active segment count;
5. binds the new active catalog generation and canonical digest into the
   chain; and
6. verifies the complete proposed catalog graph against the proposed chain.

The sealed epoch prefix, active epoch index, first segment index, and previous
catalog digest remain unchanged. The planner performs no filesystem I/O and
publishes no authority.

## Routing boundary

An active catalog below capacity uses this within-epoch plan. An active
catalog exactly at capacity uses the epoch-transition plan introduced in
version 0.10.66. The forthcoming storage transaction and runtime integration
must preserve that deterministic routing decision under the exclusive
rotation lease.

Version 0.10.70 supplies the within-epoch filesystem transaction. It rejects
capacity-full authority before mutation so callers can route that case to the
epoch transaction without an ambiguous partial handoff.
