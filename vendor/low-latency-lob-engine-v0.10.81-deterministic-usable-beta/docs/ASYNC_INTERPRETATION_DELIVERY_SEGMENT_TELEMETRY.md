# Asynchronous Delivery Segment Telemetry

Version 0.10.51 separates process-lifetime delivery progress from the state of
the currently writable segment. This distinction is required before a runtime
rotation policy can make deterministic decisions without inspecting files on
the producer path.

## Counters and gauges

`persisted_records()` remains monotonic for the lifetime of the sink, including
successful segment transitions. `current_segment_records()` and
`current_segment_committed_bytes()` describe only the active writer and reset
to zero after a successor has been opened and validated. They are updated by
the writer thread after every append or transaction abort.

`rotation_failure_count()` is monotonic and includes policy-independent
rotation refusals and failures such as an active transaction, configuration
mismatch, drain failure, storage publication failure, or successor reopen
failure.

Version 0.10.54 adds `rotation_success_count()`, incremented only after the
successor worker has restarted and producer admission has reopened.
`transaction_active()` reports whether the producer is currently constructing
a snapshot or replay transaction and therefore explains a safe policy
deferral.

The interpretation client exports these values as:

- `lob_interpretation_client_delivery_active_segment_records`
- `lob_interpretation_client_delivery_active_segment_bytes`
- `lob_interpretation_client_delivery_rotation_failures_total`
- `lob_interpretation_client_delivery_rotations_total`
- `lob_interpretation_client_delivery_transaction_active`

These metrics have no labels and therefore add no cardinality. A zero value is
reported when delivery is disabled or the configured sink does not implement
segment telemetry.

## Concurrency contract

The values are atomic observations. They are suitable for monitoring and
threshold decisions, but a group of independently loaded fields is not a
transactional snapshot. Rotation itself remains responsible for closing
admission, draining the queue, synchronizing the writer, and validating that
the successor is empty before resetting the active-segment gauges.
