# Segmented journal reclamation executor

## Scope

Version 0.9.18 adds an isolated POSIX foundation that removes at most one
unreferenced journal segment per invocation. It deliberately selects the
lowest segment ID reported as `Reclaimable` by a fresh guarded plan.

The executor is not connected to `lob-live`, `lob-replay`, configuration, or
any operator command. Windows execution fails closed as `UnsupportedPlatform`.

## Transaction

The committer must be ready and retain the topology guard, active writer, live
state, and exact selected primary snapshot/catalog/manifest paths.

One execution performs these stages:

1. build an initial bounded reclamation plan and select its oldest candidate;
2. restore the exact primary manifest and catalog and verify their selected
   in-memory identity;
3. close the active writer, reconstruct the complete primary authority, and
   compare final sequence, source identity, and state digest with the live
   engine;
4. reopen and continuity-check the active writer;
5. rebuild the complete reclamation plan and require the same oldest segment
   ID, normalized path, and observed size;
6. close the active writer again;
7. `lstat`, open without following symlinks, compare device/inode/type/size,
   acquire a non-blocking exclusive `flock`, repeat descriptor and pathname
   identity checks, and call `unlink`;
8. `fsync` and close the parent directory while the candidate descriptor
   remains locked;
9. reconstruct the complete primary authority again and compare it with live
   state; and
10. reopen and continuity-check the active writer before returning success.

The catalog and manifest are never rewritten. A deleted segment is absent from
every valid primary, retained, and conservative catalog artifact observed by
both plans.

## Result semantics

`Removed` means one candidate was unlinked, its parent directory synchronized,
the selected authority reconstructed afterward, and the active writer reopened.
`NothingToReclaim` is also a successful no-op.

Candidate change, lock contention, unsupported platform, and an unlink failure
before mutation attempt to reopen the active writer and leave the committer
ready. Primary-authority mismatch, failed restart proof, failed active-writer
reopen, failed post-delete proof, and directory-sync failure are sticky.

A directory-sync failure is reported after the file has been unlinked. The
executor still performs post-delete reconstruction and writer reopening, but
the committer remains failed because deletion durability is uncertain.

## Evidence

The reclamation suite proves:

- the retained complete catalog protects historical segment 6;
- selected compact authority protects segments 7 and 8;
- the oldest unreferenced segment 9 is the only removed file;
- pre-delete and post-delete state reconstruction both succeed;
- a second call returns `NothingToReclaim`;
- accepted-event persistence continues at global sequence 101;
- a fresh handoff restarts at sequence 101 after deletion; and
- an independent exclusive lock on segment 9 returns
  `CandidateLockUnavailable`, preserves the file, and leaves the committer
  ready.

Version 0.9.19 adds the complete deterministic logical campaign described in
[`SEGMENTED_RECLAMATION_FAILURE_CAMPAIGN.md`](SEGMENTED_RECLAMATION_FAILURE_CAMPAIGN.md).
Seven abrupt exits and seven returned failures cover restart verification,
writer reopening, locked unlink, and parent-directory synchronization.

Version 0.9.20 composes this transaction through the bounded policy API in
[`SEGMENTED_RECLAMATION_POLICY.md`](SEGMENTED_RECLAMATION_POLICY.md). Every
candidate still receives independent plans and pre/post restart proofs.

## Remaining gates

Runtime integration remains disabled. Bounded multi-candidate and policy
evidence is complete, but deployment policy values, real filesystem and
power-loss testing, lifecycle integration, and operator observability remain
required.

No caller may infer that successful local tests authorize production segment
deletion.
