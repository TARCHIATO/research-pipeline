# Asynchronous catalog-chain rotation failure campaign

Version 0.10.73 qualifies the complete asynchronous handoff composed with both
catalog-chain transaction routes. The observer is a library-only deterministic
test seam and cannot be installed through runtime configuration.

## Process-crash matrix

Twenty-one child processes exit at transaction-level boundaries:

- admission closure, worker drain, and writer release on both routes;
- successor, catalog, graph, chain-commit, and authority-verification
  boundaries for within-epoch rotation;
- successor, sealed-catalog, next-catalog, graph, chain-commit, and
  authority-verification boundaries for epoch transition; and
- successor reopen and worker restart on both routes.

Every pre-chain-commit interruption must restore generation 5. Every
post-commit interruption must restore generation 6. Old-authority cases retry
the real asynchronous handoff and reuse exact prepared artifacts; new-authority
cases open the published successor directly.

## Returned-I/O matrix

Forty-eight cases inject failures into all modeled successor, catalog, and
retained-chain operations: 21 for the within-epoch route and 27 for the epoch
route. Failures before the chain rename restore generation 5. Chain
directory-sync and directory-close failures report an uncertain transaction
outcome but restart selects generation 6 because the atomic rename completed.

After every returned failure, the released-writer sink is required to remain
sticky-failed. The test destroys it, reselects chain authority, converges any
old generation through a fresh sink, appends a live record to the selected
successor, and verifies append-only growth through a second authority
selection.

## Proven boundary

The campaign proves deterministic old-or-new authority and process-level
service recovery for the modeled filesystem contract across both capacity
routes. It does not claim physical power-loss qualification or deterministic
thread-creation failure injection.
