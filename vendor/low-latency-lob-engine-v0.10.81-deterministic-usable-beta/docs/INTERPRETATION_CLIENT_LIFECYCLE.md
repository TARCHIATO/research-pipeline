# Interpretation client lifecycle

Version 0.10.22 introduces the transport-neutral reconnect policy used by a
long-running interpretation client. The policy receives monotonic timestamps,
returns explicit `Connect` or `Stop` actions, and never sleeps or performs I/O.

An initial connection starts generation one. A failed live session schedules a
new generation after the configured initial backoff. Consecutive connection
failures double that delay up to the configured maximum. A successful
connection resets the consecutive-attempt budget and backoff, but preserves
cumulative process counters and increments the generation.

Both the number of consecutive attempts and elapsed time since the outage are
bounded. Exhausting either budget is terminal and observable. Arithmetic for
deadlines and doubled delays saturates at `uint64_t` maximum, so timestamp
wraparound cannot turn a distant retry into an immediate retry.

The policy intentionally remains separate from Unix sockets. A later transport
can reuse the same generation and retry semantics without importing local IPC
details. The I/O owner is responsible for closing the failed generation before
executing a subsequent `Connect` action.

Version 0.10.23 provides that owner for local IPC. The Unix supervisor polls
only a connected generation, closes all failed session sockets before entering
backoff, and creates a fresh decoder/recovery generation after a successful
reconnect. With the default consumer configuration, every generation must
complete and acknowledge an authoritative snapshot before accepting live
events.

The supervisor keeps process-lifetime counters even though each underlying
recovery client resets its per-generation counters on connect. Its `tick()`
method is non-sleeping and accepts monotonic time explicitly, allowing the same
logic to run under a production event loop or a deterministic test clock.

Version 0.10.24 adds a correlated `Ping` heartbeat on the persistent control
channel. A valid heartbeat must return `Ok`, must not regress behind the last
consumer sequence, and must not advertise a resynchronization requirement.
Failure closes the complete generation and enters normal reconnect backoff; a
half-open control session can therefore never coexist with a nominal data
session indefinitely.

The supervisor renders stable `lob_interpretation_client_*` Prometheus metrics
for connectivity, generations, connection outcomes, heartbeat outcomes,
replay, snapshots, acknowledgements, duplicate backlog frames, and the last
server sequence. Rendering is caller-driven and remains outside data polling.

Version 0.10.25 packages the supervisor as `lob-interpretation-client`. The
process has an independent strict configuration contract, handles `SIGINT` and
`SIGTERM`, emits lifecycle failures as JSON, and writes Prometheus textfile
metrics through same-directory rename so readers never observe a partial
render. A configured metrics write failure is terminal rather than silent.

Version 0.10.80 extends that atomic textfile with bounded runtime evidence.
Startup failures that occur before supervisor construction still publish
`up = 0`, `ready = 0`, their authority outcome, terminal reason, and exit code.
Once running, the same transaction includes exact delivery authority and
rotation-route evidence. The only inherently unpublishable outcome is failure
of the metrics publication itself, which remains an explicit JSON event and
exit code 3.

The process remains local and private: it connects only to Unix domain sockets.
This is the intended deployment boundary before adding authenticated TCP/TLS;
the reconnect and recovery policies do not depend on Unix transport details.
