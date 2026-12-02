# Interpretation-delivery catalog chain-rotation failure campaign

Version 0.10.71 qualifies the chain-aware within-epoch transaction under
abrupt process exit and deterministic returned storage failures. The campaign
runs the production transaction against real files; runtime configuration
cannot activate its observer seam.

## Abrupt-exit matrix

Five child processes exit immediately after each transaction-level boundary:

- durable empty successor prepared;
- new active catalog generation prepared;
- complete proposed graph verified;
- chain committed; and
- final authority reselected and verified.

The first three boundaries must restart on chain generation 5. The last two
must restart on generation 6. Every old-authority case retries the real
transaction and converges to generation 6; every new-authority case restores
the complete two-catalog graph directly.

## Returned-I/O matrix

Twenty-one cases inject one failure into successor creation/synchronization,
new catalog publication, or retained chain publication. They cover writes,
file synchronization, closes, publication rename, backup rotation/copy/
synchronization, and parent-directory synchronization/close.

Failures before the chain rename preserve generation 5 and converge on retry.
Chain directory-sync and directory-close failures occur after the atomic
rename, so they report an uncertain outcome while restart deterministically
selects generation 6. Callers must therefore reselect authority after any
failed durable commit whose rename may have run.

## Proven invariant

No tested interruption exposes a chain that references an absent successor or
catalog. Prepared but unreachable generation-qualified files may survive an
old-authority failure; exact-identity retry safely reuses them. The retained
chain file remains the only externally visible authority switch.
