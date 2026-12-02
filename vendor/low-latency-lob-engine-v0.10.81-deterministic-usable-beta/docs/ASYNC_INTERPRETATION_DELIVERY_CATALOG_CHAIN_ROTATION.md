# Asynchronous interpretation-delivery catalog-chain rotation

Version 0.10.72 composes the asynchronous writer handoff with the qualified
catalog-chain transactions. It is a library control-plane API; client startup
and configuration do not select chained authority yet.

## Quiescent routing protocol

`rotate_chained_segment` serializes against close and other rotations, closes
producer admission, waits for in-flight callbacks, rejects an open producer
transaction, drains and synchronizes the worker, and only then selects the
complete chain authority. Delaying selection until this boundary prevents an
active segment from being scanned while the worker is appending to it.

The selected active catalog determines the transaction:

- below descriptor capacity, the chain-aware within-epoch transaction creates
  the successor and advances both catalog and chain generations;
- at descriptor capacity, the epoch transaction seals the full catalog and
  creates a one-segment active catalog in the next epoch.

Both branches release the old writer before storage mutation, publish the
chain last as the sole authority switch, reopen exactly the transaction's
empty successor, restart the worker, and reopen producer admission. Persisted
record counters remain cumulative. The active-catalog segment gauge increments
within an epoch and resets to one after an epoch transition.

## Failure posture

Admission timeout, an active producer transaction, an empty active segment,
and authority/path mismatch before writer release preserve or resume the old
writer. Once the old writer is released, any transaction or successor-open
failure is sticky and requires process-level authority recovery. The method
never falls back to the standalone mutable catalog transaction.

## Verification

The end-to-end library test starts from a one-segment active epoch, performs a
within-epoch rotation, resumes output, reaches catalog capacity, automatically
routes the next handoff through an epoch transition, resumes output again, and
reselects the exact three-catalog graph from disk.

The composed process-crash and returned-I/O qualification is documented in
`ASYNC_INTERPRETATION_DELIVERY_CATALOG_CHAIN_ROTATION_FAILURE_CAMPAIGN.md`.
