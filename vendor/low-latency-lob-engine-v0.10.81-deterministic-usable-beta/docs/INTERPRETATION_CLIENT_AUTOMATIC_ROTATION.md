# Interpretation Client Automatic Delivery Rotation

Version 0.10.53 activates automatic segmented delivery rotation as an opt-in
client control-plane feature. `delivery_segment_rotation_bytes = 0` remains the
default and disables it.

## Configuration

- `delivery_segment_rotation_bytes` is the inclusive committed-byte trigger;
- `delivery_segment_rotation_retry_ms` rate-limits retryable pre-handoff
  refusals;
- `delivery_segment_rotation_admission_timeout_ms` bounds producer quiescence.

Automatic rotation requires segmented delivery. Configuration rejects a
threshold that does not leave at least one maximum-sized record between the
trigger and the hard file limit. Operators must leave additional capacity for
the largest expected snapshot or replay transaction and for records accepted
within one supervisor poll cycle. The hard file limit remains a fatal safety
boundary, not a rotation target.

## Runtime behavior

The client evaluates the policy after each supervisor tick, when no upstream
callback is executing on the event-loop thread. It observes active-segment
records, committed bytes, sink readiness, and the producer transaction state.
An empty segment, a segment below threshold, or an open transaction is not
rotated.

An eligible segment uses the existing admission-close, queue-drain, full
authority publication, successor-open, and worker-restart transaction. A
successful transition logs the newly published catalog generation. Admission
timeout, transaction-active, and active-empty races are retryable after the
configured monotonic backoff. Configuration mismatch, drain failure, storage
publication failure, successor reopen failure, and unavailable state terminate
the client with the delivery failure exit code. This prevents continued output
after authority becomes uncertain.

Catalog-capacity exhaustion is also non-retryable, but is detected before
admission closes or the active writer is released. Operators can alert in
advance using the remaining-capacity gauge documented in
[`INTERPRETATION_DELIVERY_CATALOG_CAPACITY.md`](INTERPRETATION_DELIVERY_CATALOG_CAPACITY.md).

The end-to-end configuration test bootstraps generation 1, appends a valid live
record, restarts the client, triggers rotation from startup telemetry, and
verifies a sealed one-record segment followed by an empty generation-2 active
segment.
