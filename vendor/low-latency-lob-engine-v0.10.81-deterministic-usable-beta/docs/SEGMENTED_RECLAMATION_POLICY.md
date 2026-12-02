# Bounded segmented reclamation policy

## Scope

Version 0.9.20 adds a disconnected policy layer above the independently proven
single-candidate transaction. It can process several unreferenced canonical
segments in one call without weakening any planner, inode, lock, durability, or
restart check.

The API is not connected to runtime configuration or an operator command. The
policy contract defines safe mechanics; it does not select production values.

## Policy fields

`maximum_segments_per_run` and `maximum_bytes_per_run` must both be non-zero.
The segment bound cannot exceed the planner's 65,536-entry observation limit.
An invalid policy returns `PolicyInvalid` before planning or mutation.

`minimum_reclaimable_segments_to_retain` preserves a safety tail among only the
currently unreferenced candidates. Candidates are ordered by canonical segment
ID, so repeated deletion removes the lowest IDs and retains the newest IDs.
Selected, retained, and conservative catalog dependencies remain protected by
the planner regardless of this value.

Wall-clock age and filesystem timestamps are deliberately excluded. They are
not authority metadata and can change independently of journal ordering.

## Execution

Before each candidate, the batch rebuilds the complete guarded reclamation plan.
It stops before mutation when retention is satisfied or the next candidate
would exceed either run limit. Otherwise it calls `execute_one`, including that
transaction's two plans, exact primary binding, pre/post restart proofs,
inode-checked locked unlink, parent-directory synchronization, and active-writer
continuity checks.

The successful stopping states are:

- `RetentionSatisfied`: no deletion is permitted by the retention tail;
- `SegmentLimitReached`: another candidate exists but the count budget is
  exhausted; and
- `ByteLimitReached`: the next complete candidate does not fit the remaining
  byte budget.

Limits never authorize a partial-file operation. A zero-byte candidate consumes
the segment budget but no byte budget.

## Partial progress and failure

The result records ordered removed descriptors, total observed removed bytes,
the latest single-candidate result, the remaining observed candidate count, and
the next pending candidate when one still exists.

The batch stops at the first single-candidate failure. A refused unlink reports
the already completed removals, leaves the failed candidate pending, and can
leave the committer ready. A failure after unlink records that physically
removed candidate before returning `ExecutionFailed`; sticky quarantine remains
owned by the single-candidate transaction.

No rollback is attempted. Recreating an unreferenced segment after durable
unlink would introduce a new, unproven filesystem mutation and is forbidden.

## Evidence

The bounded reclamation tests prove:

- ascending deletion under a two-segment run bound;
- preservation of the configured newest-candidate safety tail;
- idempotence once retention is satisfied;
- exact stopping before a candidate that exceeds the remaining byte budget;
- rejection of zero or oversized policy bounds without mutation;
- fail-fast partial progress when the second unlink is refused;
- accounting of both removals when the second directory sync fails; and
- successful fresh primary-authority restart after every scenario.

## Remaining gates

Runtime reclamation remains disabled. Activation still requires approved
deployment policy values, lifecycle scheduling and shutdown ownership,
Prometheus/alert/operator visibility, and physical power-loss qualification on
deployment-class filesystems and storage devices. Manual deletion remains
forbidden.

Version 0.9.21 adds the non-destructive experiment record and verifier described
in [`STORAGE_POWER_LOSS_QUALIFICATION.md`](STORAGE_POWER_LOSS_QUALIFICATION.md).
It does not itself complete physical power-loss qualification.
