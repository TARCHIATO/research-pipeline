# Segmented reclamation failure campaign

## Scope

Version 0.9.19 adds deterministic crash and returned-operation evidence for the
isolated single-candidate POSIX executor. The production default observer is
null and no runtime configuration can install the test seam.

The campaign does not activate reclamation in `lob-live`, `lob-replay`, or an
operator command. It tests logical process failure on the host filesystem; it
is not physical power-loss evidence.

## Process-exit boundaries

Each case forks after creating the same complete and compact retained authority.
The child acquires the topology guard, starts one reclamation, and exits
immediately when the selected boundary is observed:

| Boundary | Candidate after exit |
| --- | --- |
| pre-delete primary restart verified | present |
| pre-delete active writer reopened | present |
| candidate inode exclusively locked and revalidated | present |
| candidate unlinked | absent |
| parent directory synchronized and closed | absent |
| post-delete primary restart verified | absent |
| post-delete active writer reopened | absent |

After every exit, the parent obtains a new topology guard and reconstructs the
exact primary authority at journal sequence 100 with active segment 8 and the
expected state digest. An exit before `unlink` preserves segment 9. An exit at
or after the successful `unlink` observes segment 9 as absent on the live
filesystem.

## Returned-operation failures

One-shot injection covers every executor-owned operation that is not already
covered by lower-level snapshot, catalog, manifest, and journal campaigns:

| Injected failure | Result | Candidate | Committer |
| --- | --- | --- | --- |
| pre-delete restart | `PreDeleteVerificationFailed` | present | failed |
| pre-delete writer reopen | `ActiveWriterReopenFailed` | present | failed |
| candidate unlink | `CandidateUnlinkFailed` | present | ready |
| parent-directory sync | `DirectorySyncFailed` | absent | failed |
| parent-directory close | `DirectorySyncFailed` | absent | failed |
| post-delete restart | `PostDeleteVerificationFailed` | absent | failed |
| post-delete writer reopen | `ActiveWriterReopenFailed` | absent | failed |

The injected directory-close case still closes the descriptor and reports the
simulated close result as uncertain. Both directory failures perform the
post-delete restart and writer-reopen attempts before returning sticky failure.

An injected unlink failure occurs before mutation. The candidate descriptor is
unlocked and closed, the active writer is continuity-checked and reopened, and
the committer remains usable for a later retry. Failures involving authority
verification or any uncertainty after unlink quarantine the committer until a
fresh process restart.

## Recovery invariant

Every returned-failure case destroys the affected committer and performs a
fresh segmented handoff. All seven cases reconstruct the selected primary
manifest/catalog pair, journal sequence 100, active segment 8, source identity,
and expected book state. This proves that the injected executor failure cannot
create a mixed or unrecoverable authority.

The campaign deliberately distinguishes logical recovery from deletion
durability. A successful `fsync` in these tests establishes the system-call
contract only. Filesystem-, mount-, controller-, and device-specific behavior
must be qualified through abrupt host/power interruption on deployment-class
storage.

## Remaining gates

Version 0.9.20 adds bounded repeated execution and the explicit policy contract
described in
[`SEGMENTED_RECLAMATION_POLICY.md`](SEGMENTED_RECLAMATION_POLICY.md). Runtime
reclamation remains disabled pending deployment policy values, lifecycle and
observability integration, and target-filesystem physical power-loss tests. No
test result in this campaign authorizes manual segment deletion.
