# Interpretation Delivery Bootstrap Failure Campaign

## Scope

Version 0.10.48 proves restart convergence for the complete first-authority
transaction introduced in version 0.10.47. No production behavior changes;
the additional observer operations and boundaries remain inaccessible through
runtime configuration.

## Abrupt process exits

Twelve child-process cases terminate after:

- segment 0 creation, synchronization, close, and parent-directory sync;
- catalog temporary write, sync, close, and retained-backup rotation;
- catalog atomic publication and parent-directory sync;
- bootstrap publication completion and final primary verification.

Before catalog rename, retry must finish a new initialization from the durable
empty segment residue. At or after rename, retry must select generation 1 as an
existing authority without rewriting it.

## Returned operation failures

Eleven cases inject each operation reachable during an initial publication:
five segment/directory operations and six temporary/catalog/directory
operations. Backup-copy operations are intentionally absent because no prior
primary or retained generation exists during a valid bootstrap.

Every failed call is followed by a clean retry. The retry must return the
expected `Initialized` or `ExistingAuthority` status, restore catalog generation
1, select the exact canonical segment-0 path, verify the empty descriptor, and
leave no catalog temporary file.

The campaign models process interruption and returned POSIX failures. Physical
storage power-loss behavior remains governed by the separate qualification
procedure and target filesystem/device guarantees.
