# Error policy

## Objective

Errors are handled according to their effect on authoritative state, not their
logging severity. Continuing the process is acceptable only when the engine can
prove that the affected state remains correct.

The hot path records bounded structured anomaly events into an asynchronous
channel. Dedicated files, dashboards, and future remote clients are sinks of
that channel; synchronous file writes are not performed per market message.

## Error classes

### Class 0: expected conditions

Examples include irrelevant non-UDP frames, recognized heartbeats, clean end of
session, and stale duplicates already applied.

Action:

- update relevant counters;
- do not emit warning-level logs per occurrence;
- do not change validity.

### Class 1: recoverable anomaly

Examples include a forward sequence gap for which complete replay is available,
a transient rerequest timeout within retry budget, or consumer UDP loss covered
by replay.

Action:

- move the affected session to `RECOVERING` before applying later data;
- emit one structured state-transition alert;
- recover and validate the complete range;
- return to `VALID` only after successful ordered application;
- retain counters and recovery duration.

### Class 2: rejected event with preserved state

Examples can include an invalid query, unauthorized control request, malformed
traffic proven not to belong to the configured feed, or a duplicate event whose
prior application is known.

Action:

- reject without mutation;
- emit a rate-limited structured anomaly where operationally useful;
- preserve validity only when non-impact is proven.

### Class 3: state-threatening anomaly

Examples include unrecoverable feed gaps, malformed messages inside the active
sequence, unknown referenced orders where the venue contract requires them to
exist, duplicate active order IDs, replacement collisions, invalid quantity
transitions, contradictory instrument identity, or incomplete recovery.

Action:

- stop official publication for the affected validity scope;
- enter `QUARANTINED`;
- retain raw diagnostic context within configured privacy and size bounds;
- initiate an automatic full rebuild when a trusted source is available;
- require verified state equivalence before returning to `VALID`.

### Class 4: process or durability failure

Examples include journal commit failure, corrupt trusted startup artifacts with
no valid fallback, invariant violation indicating memory/state corruption,
resource exhaustion without a bounded fallback, or inability to enforce the
single-writer ownership contract.

Action:

- mark health and readiness unhealthy;
- stop accepting authoritative input or publication;
- attempt bounded orderly shutdown only if safe;
- exit non-zero for process supervision;
- never write a final snapshot from state known to be invalid.

## Book-operation policy

Initial conservative classification is:

| Condition | Default action |
| --- | --- |
| Duplicate active order ID | Quarantine session |
| Replace to active new ID | Quarantine session |
| Cancel/execute/delete unknown order | Quarantine session |
| Cancel/execute greater than remaining quantity | Quarantine session |
| Zero quantity add or replacement | Reject and quarantine unless specification permits it |
| Invalid side or price encoding | Quarantine session |
| Unknown instrument locate in active session | Recover directory state or quarantine |
| Repeated stale feed sequence | Drop and count duplicate |
| Changed session on a bound channel | Quarantine and require verified rebuild |
| Unknown but correctly framed ITCH type | Follow adapter compatibility policy |
| Publication filter excludes event | Retain state; do not treat as an error |

Adapters may refine a classification only with a cited venue rule and tests.
Configuration cannot downgrade an invariant violation into silent acceptance in
production mode. Replay analysis may offer an explicitly non-authoritative
best-effort mode whose outputs are permanently marked invalid.

## Recovery failure policy

Recovery is atomic from the validity perspective. Missing messages may be staged
while live packets are buffered within configured bounds. Official state does
not advance past the gap until:

1. every missing feed sequence is present;
2. every recovered message passes framing and protocol validation;
3. messages are applied in exact sequence order;
4. buffered live messages connect contiguously to the recovered range;
5. reconstruction invariants pass.

If any condition fails, the session is quarantined. Retry uses exponential or
bounded scheduled backoff outside the hot path. Exhausted retry budget triggers
a full snapshot/GLIMPSE-style rebuild or operator-visible terminal quarantine.

## Scope and isolation

An error is contained at the narrowest scope whose correctness can be proven:

- consumer;
- instrument;
- session/channel;
- feed;
- process.

The initial Nasdaq implementation may quarantine a complete session for order
lifecycle errors because order sequence correctness is session-wide. A failure
on one session must not alter another session's sequence state, but deployments
may stop all official output when configured consumers require an atomic
multi-channel market view.

## Alert record

Every state-changing alert includes:

- stable event name and schema version;
- severity and error class;
- wall-clock and monotonic timestamps;
- process instance and software version;
- feed, channel, session, and trading day when available;
- instrument and order IDs when applicable;
- expected and observed feed sequence;
- prior and new validity state;
- bounded reason and numeric error code;
- recovery attempt and outcome;
- correlation ID linking related alerts.

Credentials, passwords, raw authorization headers, and unrestricted packet
payloads are prohibited. Raw diagnostic samples use a separate bounded capture
facility with explicit permissions and retention.

## Metrics and logs

Counters are preferred for repeated conditions. Logs describe transitions and
actionable context. A gap of 1,000 messages produces one transition log plus
counters, not 1,000 error lines.

Required metric families include:

- received, decoded, rejected, unsupported, and malformed messages;
- gaps, duplicates, requested and recovered messages;
- recovery attempts, failures, and duration;
- validity state by bounded feed/channel labels;
- order lifecycle conflicts and invariant failures;
- publication drops, replay requests, and compromised streams;
- journal/snapshot commits, failures, and recovery truncations;
- queue occupancy/high-water marks and capacity failures.

Order IDs, symbols, and unbounded session values must not be Prometheus labels.
They belong in sampled structured diagnostics or queryable state.

## Health and readiness

`/healthz` answers whether the process and required internal workers are
functioning. `/readyz` answers whether the instance can serve authoritative data
for its configured role.

A live instance is not ready while initializing, recovering required sessions,
quarantined, durability-compromised, or unable to publish its official stream.
A replay analysis job may be healthy while intentionally producing invalid
best-effort output, but that output must carry invalid validity metadata.

## Control-plane policy

Initial control endpoints bind to loopback or an explicitly private interface.
Mutating operations require authentication when remote access is later enabled,
are audited, and use idempotency tokens where retries are possible.

Safe initial operations include state inspection, bounded instrument queries,
snapshot request, rebuild request, log-level change, and graceful shutdown.
No endpoint may mutate individual orders in the reconstructor.

## Operator recovery

Automatic recovery is preferred, but manual actions remain explicit state
transitions. An operator may request rebuild or shutdown; an operator cannot
mark an unverified book valid. Promotion to `VALID` requires machine-verifiable
continuity, artifact integrity, and invariant checks.
