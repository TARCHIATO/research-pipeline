# Interpretation replay window

Version 0.10.12 introduced the retention foundation. Version 0.10.14 added a
separate local replay endpoint, and version 0.10.15 wires it into runtime
configuration and metrics. Both capabilities are disabled by default and
do not change the existing snapshot barrier or live Unix stream behavior.

## Configuration

Under `[interpretation_export]`:

```ini
replay_max_events = 0
replay_max_bytes = 0
replay_enabled = false
replay_max_pending_bytes = 8388608
replay_socket_path = /var/run/lob-engine/interpretation-replay.sock
```

Both values must be non-zero to enable retention. The runtime also requires
the Unix interpretation stream and snapshot publication to be enabled. The
event ceiling bounds the number of retained frames; the byte ceiling bounds
the serialized canonical wire memory. The smaller effective window wins.
The endpoint itself is enabled separately by the runtime configuration and
uses the pending-byte ceiling to bound one response transaction. Runtime
startup fails closed if the endpoint is enabled without the Unix stream,
snapshots, or both retention bounds.

## Stored data

The history stores complete encoded `Event` frames, not C++ event objects. It
therefore retains the exact portable bytes a future consumer-facing replay
endpoint will send. Snapshot-ready boundary markers are not retained as replay
events; other quality and control records remain in the sequence so no
kinetic-sequence hole is introduced. A successful snapshot reset clears the
window and establishes the snapshot's `last_kinetic_sequence` as the replay
origin.

## Range semantics

`range_after(last_applied_sequence)` returns every retained event strictly
after the requested sequence only when the complete contiguous suffix remains
available. It fails closed when the history is disabled, empty, older than the
oldest retained frame, or ahead of the newest retained frame. It never returns
a partial range for an unavailable prefix.

When the oldest frame is sequence `N`, a request for `N - 1` is valid. A
request below that boundary is rejected because the consumer cannot prove
continuity from the retained data. Eviction always removes whole frames from
the oldest side.

## Replay endpoint

The replay endpoint is a private `0600` Unix stream with one active client.
The client sends one `RequestReplay` control frame containing its last applied
kinetic sequence. The server answers with one `ReplayAvailable` or
`ReplayUnavailable` control response, followed by the complete retained event
frames when available, and then closes the connection. A request is never
partially served: if the response plus all frames cannot fit the configured
pending-byte bound, the server returns `ReplayUnavailable`.

The client validates the request correlation id, response status, exact frame
count, event frame type, and contiguous kinetic sequence through the advertised
last sequence. Malformed requests, invalid provider output, peer failures, and
allocation pressure close the transaction. This endpoint is intentionally
local and unauthenticated; TLS, authentication, authorization, audit logging,
and remote access remain later hardening work. Runtime exports endpoint
counters and the active-client gauge under the
`lob_interpretation_replay_` Prometheus prefix.

Since version 0.10.16, an unavailable response distinguishes disabled or empty
retention, a request before or ahead of the retained window, a transaction
resource limit, and invalid retained history. The range remains empty for all
unavailable responses, so consumers can select snapshot fallback without
parsing server log text.

## Client-side batch validation

Version 0.10.17 adds a transport-neutral validator for complete replay batches.
Before any client state is mutated it checks request correlation, the echoed
base sequence, status/reason consistency, frame and byte ceilings, exact range
metadata, canonical event framing, contiguous kinetic sequences, and one stable
source identity. The Unix replay client uses this validator as its final
acceptance gate; other transports can reuse the same contract.

## Consumer recovery

Version 0.10.18 lets `InterpretationConsumer` apply a validated replay batch as
one recovery transaction. A detected live gap can therefore retain its last
accepted sequence, obtain the missing suffix, apply it through the temporary
`Replay` state, and resume `Live` at the next contiguous event. Malformed,
wrong-source, unavailable, or empty recovery batches remain behind the
snapshot-required barrier. The socket integration test covers delivery,
consumer application, and continuation with the next live event.
