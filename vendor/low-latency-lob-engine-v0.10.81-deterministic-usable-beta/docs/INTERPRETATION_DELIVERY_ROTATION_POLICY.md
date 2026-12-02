# Interpretation Delivery Rotation Policy

Version 0.10.52 introduces the decision component used to activate automatic
segmented delivery rotation. The policy is independent from sockets, files,
catalogs, and wall-clock access: its caller supplies a monotonic timestamp and
one atomic observation of the delivery sink.

## Decision order

The policy evaluates conditions in a fixed order:

1. a zero byte trigger disables the policy;
2. an unavailable sink cannot rotate;
3. an empty active segment is never rotated;
4. a segment below the configured byte trigger is retained;
5. an open producer transaction defers rotation;
6. a previous failed attempt defers rotation until its monotonic deadline;
7. otherwise the caller receives `Rotate`.

Transaction deferral precedes retry backoff so operational telemetry identifies
the stronger safety reason. Comparisons are inclusive: a segment whose
committed byte count equals the trigger is eligible.

## Outcome feedback

The caller must report every attempted outcome. Success clears any retry
deadline. Failure advances the deadline by `retry_backoff_ns`, using saturating
arithmetic so monotonic-clock values near `UINT64_MAX` cannot wrap and cause an
immediate retry storm.

The policy status keeps evaluations, requests, successful and failed outcomes,
transaction deferrals, backoff deferrals, the next retry deadline, and the last
decision. These counters are process-local control-plane evidence; catalog and
segment files remain the durable authority.

Runtime configuration and activation are intentionally deferred to the next
version so the pure policy can be reviewed and tested independently from the
client lifecycle.
