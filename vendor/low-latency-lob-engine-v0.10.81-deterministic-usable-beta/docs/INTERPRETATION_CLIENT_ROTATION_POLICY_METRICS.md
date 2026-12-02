# Interpretation Client Rotation Policy Metrics

Version 0.10.57 publishes the process-local decision state of automatic
delivery rotation. These metrics complement sink-level rotation counters: the
policy explains why a rotation was or was not requested, while the sink reports
what happened after a request entered the handoff mechanism.

The atomic Prometheus textfile contains the following unlabeled series:

- `lob_interpretation_client_delivery_rotation_policy_enabled`
- `lob_interpretation_client_delivery_rotation_policy_evaluations_total`
- `lob_interpretation_client_delivery_rotation_policy_requests_total`
- `lob_interpretation_client_delivery_rotation_policy_successes_total`
- `lob_interpretation_client_delivery_rotation_policy_failures_total`
- `lob_interpretation_client_delivery_rotation_policy_transaction_deferrals_total`
- `lob_interpretation_client_delivery_rotation_policy_backoff_deferrals_total`

The enabled gauge is one only when the configured byte trigger is non-zero.
Evaluations occur once per completed client event-loop iteration. A request is
counted when the threshold, readiness, non-empty, transaction, and retry-deadline
gates all permit an attempt. Every request must subsequently be recorded as a
policy success or failure.

Transaction deferrals identify snapshots or replays that safely postpone a
rotation. Backoff deferrals identify iterations suppressed after a retryable
pre-handoff refusal. The retry deadline itself is monotonic-process state and
is deliberately not exported as a wall-clock timestamp.

All series are emitted in the same temporary-file, flush, and atomic-rename
transaction as the supervisor metrics. They introduce no labels and no market-
data hot-path work.
