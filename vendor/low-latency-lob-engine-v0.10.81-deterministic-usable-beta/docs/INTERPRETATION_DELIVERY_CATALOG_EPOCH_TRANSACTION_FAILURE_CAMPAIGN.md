# Interpretation-delivery catalog epoch transaction failure campaign

Version 0.10.68 qualifies the multi-artifact epoch transaction under abrupt
process exit and deterministic returned storage failures. The campaign runs
the production transaction against real files; no runtime configuration can
activate its observer seam.

## Abrupt-exit matrix

Six child processes exit immediately after each transaction-level boundary:

- durable empty successor prepared;
- sealed replacement catalog prepared;
- next active catalog prepared;
- complete proposed graph verified;
- chain committed; and
- final authority reselected and verified.

The first four boundaries must restart on chain generation 5. The last two
must restart on generation 6. Every old-authority case then retries the real
transaction and converges to generation 6; every new-authority case restores
the complete three-catalog graph directly.

## Returned-I/O matrix

Twenty-seven cases inject one failure into successor creation/synchronization,
the first or second catalog publication, or retained chain publication. They
cover writes, file synchronization, closes, publication rename, backup
rotation/copy/synchronization, and parent-directory synchronization/close.

Failures before the chain rename preserve generation 5 and converge on retry.
Chain directory-sync and directory-close failures occur after the atomic
rename, so they report an uncertain outcome while restart deterministically
selects generation 6. This distinction is intentional: callers must always
reselect authority after any failed durable commit whose rename may have run.

## Proven invariant

No tested interruption exposes a chain that references an absent successor or
catalog. Prepared but unreachable generation-qualified files may survive an
old-authority failure; exact-identity retry safely reuses them. The chain file
remains the only externally visible authority switch.
