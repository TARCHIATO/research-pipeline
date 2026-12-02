# Interpretation control protocol

This document defines the control-plane wire contract introduced in version
0.10.9 and its local endpoint in version 0.10.10. Version 0.10.13 extends the
control schema for replay metadata. Version 0.10.16 makes replay
unavailability machine-readable. The control plane is deliberately separate
from the interpretation data stream. Version 0.10.14 also defines the local
one-shot replay transaction that consumes the `RequestReplay` capability.
Control messages use the same portable `LOBIPC1` frame envelope as events and
snapshots, but a future implementation must expose them on a separate private
Unix endpoint. A data consumer must never have to parse control messages on its
event stream.

## Frame types

The existing 16-byte frame header remains authoritative:

- 8-byte magic: `LOBIPC1` followed by a zero byte;
- protocol version: unsigned 16-bit little-endian, currently `1`;
- frame type: unsigned 8-bit;
- reserved header flags: unsigned 8-bit, always zero;
- total frame size: unsigned 32-bit little-endian, including the header;
- maximum total frame size: 1 MiB.

Control requests use frame type `6`. Their fixed body is:

| Field | Encoding |
| --- | --- |
| schema version | u32, currently `2` |
| request id | u64, non-zero, client-chosen correlation id |
| kind | u8 |
| reserved | u8, zero |
| reserved | u16, zero |
| last kinetic sequence | u64, zero means no applied sequence |

Control responses use frame type `7`. Their fixed body is:

| Field | Encoding |
| --- | --- |
| schema version | u32, currently `3` |
| request id | u64, copied from the request |
| status | u8 |
| resynchronization required | strict boolean u8 |
| reserved | u8, zero |
| replay unavailable reason | u8 |
| server kinetic sequence | u64 |
| acknowledged kinetic sequence | u64 |
| replay first sequence | u64 |
| replay last sequence | u64 |
| replay frame count | u64 |

All fields are canonical little-endian values. Unknown frame types, non-zero
reserved bytes, invalid enum values, zero request ids, unsupported schema
versions, truncation, and trailing body bytes are rejected before dispatch.

## Request semantics

`Ping` asks whether the private control plane is responsive. It does not alter
the engine or publication state. `RequestResynchronization` tells the engine
that the consumer cannot safely continue from its reported sequence. It is a
control intent, not proof that a snapshot has already been delivered.
`Acknowledge` records the last kinetic sequence the consumer has applied.
`RequestReplay` asks a dedicated replay endpoint for the complete retained
suffix strictly after the reported sequence. It does not request replay on the
live publication socket.

Requests are correlated by `request_id`. The sequence field is advisory input
from the consumer and must not be used to advance authoritative producer
state. A future endpoint must define duplicate request handling explicitly;
mutating control requests should be idempotent and replay-resistant before
the endpoint is exposed beyond the local machine.

## Response semantics

`Ok` means the request was accepted by the control handler. `ResyncRequired`
means the consumer must obtain a complete snapshot before treating subsequent
events as authoritative. `Rejected` means the request was understood but not
accepted in the current state. `Unsupported` is reserved for a future version
or capability that is syntactically valid but unavailable.

`server_kinetic_sequence` is the producer's current publication position at
response time. `acknowledged_kinetic_sequence` echoes the sequence accepted by
the handler. `ReplayAvailable` reports the exact retained range in the three
replay fields. `ReplayUnavailable` carries zero range metadata and one typed
reason: `Disabled`, `Empty`, `BeforeWindow`, `AheadOfWindow`, `ResourceLimit`,
or `InvalidHistory`. A non-replay response carries reason `None`. Neither field
creates exactly-once delivery. A consumer still
needs the snapshot boundary and contiguous event checks already defined by the
interpretation consumer contract.

## Deliberate non-goals of this lot

The 0.10.10 control endpoint adds a separate 0600 Unix socket with one active client,
owner-thread dispatch, bounded request parsing, bounded response backpressure,
correlation checks, and timeout-bounded client calls. A malformed request
disconnects the client and cannot mutate the engine. Runtime control is
explicitly enabled only together with the Unix data stream and snapshots;
resynchronization requests set the existing publication bridge's snapshot
barrier.

The endpoints are still local and unauthenticated. Replay is served by a
separate one-shot 0600 endpoint and does not mutate the live publication socket
or add a new engine mutation command. TLS, authentication,
authorization, audit logging, replay-resistant mutating operations, and remote
access remain later hardening work.

The runtime metrics endpoint exposes control-plane counters with the
`lob_interpretation_control_` prefix, including requests, queued and sent
responses, accepted and closed clients, malformed requests, handler failures,
backpressure disconnects, and the current client-connected gauge. Replay
endpoint counters use the separate `lob_interpretation_replay_` prefix.
These values are sampled from owner-side endpoints with relaxed atomics; they
are diagnostic observations and do not provide delivery acknowledgements.
