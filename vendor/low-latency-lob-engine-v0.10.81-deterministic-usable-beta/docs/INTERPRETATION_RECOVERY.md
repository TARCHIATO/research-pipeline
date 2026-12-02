# Interpretation client recovery

Version 0.10.19 introduces a transport-neutral recovery state machine. It does
not own sockets and never mutates producer state. A client I/O owner reports
stream, replay, snapshot-request, and acknowledgement outcomes; the machine
returns the next explicit action.

Version 0.10.20 adds `UnixInterpretationRecoveryClient`, the first I/O owner
for that policy. It owns one data client and one persistent control client,
creates a bounded one-shot replay client when a gap is detected, applies the
returned batch transactionally, and acknowledges the recovered sequence before
live polling resumes.

Version 0.10.21 completes the local recovery loop. Replay unavailability or a
bounded replay transport failure automatically issues a correlated
`RequestResynchronization`, waits for the authoritative snapshot on the data
socket, and acknowledges its terminal sequence. Live reads remain paused while
the request is in flight and resume only after acknowledgement.

## Recovery sequence

An initial connection waits for the publisher's authoritative snapshot and
then acknowledges its kinetic sequence. In `Live`, a consumer gap transitions
to `ReplayRequired` without advancing the last safe sequence. After the caller
marks the replay request in flight, a successful transactional replay requires
an acknowledgement. An unavailable or rejected replay requests a snapshot.

The snapshot control response must explicitly report `ResyncRequired`. The
state machine then waits for the normal data stream to complete an authoritative
snapshot and acknowledges the resulting sequence before returning to `Live`.

Invalid transitions, fatal stream results, rejected snapshot requests, invalid
acknowledgements, and inconsistent acknowledged/server sequences fail closed.
The machine exposes aggregate replay, snapshot, acknowledgement, and failure
counters without allocating or performing I/O.

## Ownership boundary

The state machine deliberately separates recovery policy from Unix sockets.
The same transitions can later drive authenticated TCP/TLS clients. During
`ReplayInFlight`, `SnapshotRequestInFlight`, or `AcknowledgementRequired`, an
I/O owner should pause live reads; already queued live frames remain a transport
backlog and are validated when polling resumes.

## Unix client contract

`connect()` establishes the data and control sessions. Replay connections are
opened only on demand and serve exactly one correlated request. Every replay or
control wait uses the configured finite timeout, and replay bytes remain bounded
independently from the stream decoder buffer.

The poll result distinguishes replay attempts, replay completion, snapshot
fallback, snapshot request acceptance, snapshot completion, acknowledgement,
and duplicate backlog frames. A replay fallback is recoverable, but a rejected
or timed-out snapshot request fails closed because no safe continuation remains.

## Live backlog after recovery

The data socket is not drained while replay, resynchronization, or
acknowledgement is in flight. On resume, a frame already covered by replay or
the snapshot is classified as a duplicate and ignored without opening another
gap. The next contiguous frame remains acceptable. Session counters expose
replay transport failures, replay frames applied, snapshot fallbacks and
completions, acknowledgements, completed recovery cycles, live resumes, ignored
duplicate frames, and terminal failures.
