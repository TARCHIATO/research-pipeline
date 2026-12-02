# Asynchronous Interpretation Delivery Rotation

## Scope

Version 0.10.44 connects the asynchronous interpretation delivery file sink to
the verified segmented rotation transaction. This is a library control-plane
API. It is not exposed in the interpretation-client configuration and no byte,
time, or record threshold triggers it automatically.

The caller must stop upstream callbacks before invoking `rotate_segment`.
The sink also closes an internal admission gate, but a callback that races with
that gate is rejected according to the existing fail-closed delivery contract;
the sink does not silently block or buffer an unbounded producer.

## Handoff protocol

The sink performs the following transition while serializing `close` and
rotation operations:

1. restore the current catalog and require its canonical active path to match
   the file currently owned by the sink;
2. close producer admission and wait for every callback already inside the
   sink to leave, under an explicit timeout;
3. refuse rotation while the producer-side queue transaction is active and
   reopen admission without stopping the worker;
4. request worker stop; the worker drains all published commands, synchronizes
   the file, and terminates;
5. require no writer-side transaction and a non-failed drain;
6. release the exclusive writer lease;
7. execute the offline segment rotation transaction;
8. open the catalog-published empty successor with tail repair disabled;
9. restart the worker and reopen producer admission.

The streaming queue itself is retained across the handoff. It must be empty
after the drain, and its cumulative queue telemetry therefore remains
monotonic. Persisted-record telemetry uses a per-segment base so it also remains
monotonic across any number of rotations.

## Fail-closed behavior

Configuration mismatch, a zero admission timeout, timeout before producer
quiescence, and an active producer transaction do not stop the existing worker.
An empty active file is detected only after a complete drain; the same writer
and worker are resumed without publishing a catalog generation.

Once the old writer has been released, storage-rotation or successor-reopen
failure is sticky. The queue fails and producer admission remains closed. This
is intentional because the catalog may already have crossed its atomic
authority switch, so continuing on an inferred file would risk split
authority. A process-level restart or a future explicit authority-recovery API
must restore the selected catalog before service resumes.
The primary-only restart selector needed for that process-level recovery is
documented in
[`INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY.md`](INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY.md).

`AsyncDeliveryFileStatus` reports the admission gate and a separate rotation
failure count. `AsyncDeliveryRotationResult` distinguishes unavailable state,
admission timeout, active or empty transaction state, configuration mismatch,
drain failure, storage failure, and successor reopen failure.

## Verification

Focused evidence covers:

- growth of the initially cataloged active segment before rotation;
- queue drain, file synchronization, writer release, authority publication,
  successor reopen, and resumed live output;
- monotonic persisted-record telemetry across the segment boundary;
- a second offline rotation after resumed writes, proving the published-prefix
  model and final three-segment topology;
- refusal during an active snapshot transaction followed by abort and a
  successful retry;
- refusal of an empty active segment while preserving readiness and subsequent
  output.

Version 0.10.46 adds five runtime handoff boundaries and composes them with all
durable rotation boundaries and returned storage failures. Every case performs
a process-level primary-authority selection, opens a fresh sink on the selected
active segment, resumes live output, and completes a subsequent rotation. See
[`ASYNC_INTERPRETATION_DELIVERY_ROTATION_FAILURE_CAMPAIGN.md`](ASYNC_INTERPRETATION_DELIVERY_ROTATION_FAILURE_CAMPAIGN.md).

Thread-creation fault injection, configuration, and automatic rotation policy
remain later decisions.
