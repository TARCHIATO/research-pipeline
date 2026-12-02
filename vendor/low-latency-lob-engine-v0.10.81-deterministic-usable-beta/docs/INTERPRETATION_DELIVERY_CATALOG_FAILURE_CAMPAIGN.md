# Interpretation Delivery Catalog Failure Campaign

## Scope

Version 0.10.41 verifies the isolated format-1 catalog publisher under returned
filesystem failures and abrupt process exits. The observer is test-only and is
not reachable from runtime configuration.

The campaign starts each case with a valid generation-1 primary and retained
backup. It attempts to publish generation 2, verifies the exact process-visible
primary authority after interruption, then publishes generation 3 to prove
that stale temporary or rotated backup state does not prevent recovery.

## Abrupt-exit boundaries

A child process exits immediately after each of these boundaries:

- temporary file write;
- temporary file synchronization;
- temporary file close;
- retained-backup rotation;
- previous-primary copy;
- backup synchronization;
- primary publication rename;
- parent-directory synchronization.

Every boundary before the primary rename restores generation 1. Boundaries at
or after the rename restore generation 2. No process-visible mixed or invalid
primary is accepted.

## Returned-operation failures

Deterministic failures cover temporary write, sync, and close; backup rotation,
copy, sync, and close; publication rename; and directory sync and close.
Failures before publication retain generation 1. A directory failure is
reported to the caller even though the renamed generation-2 primary is already
process-visible. This distinction is intentional: the publisher never claims
stable-storage durability after a failed directory operation.

After every case, a clean publication of generation 3 succeeds, restores
exactly, and consumes any stale temporary file.

## Guarantee boundary

This campaign proves deterministic process-crash and returned-I/O behavior on
the test filesystem. It does not claim power-loss durability for a production
filesystem, controller, or device. Storage qualification remains a separate
deployment gate.
