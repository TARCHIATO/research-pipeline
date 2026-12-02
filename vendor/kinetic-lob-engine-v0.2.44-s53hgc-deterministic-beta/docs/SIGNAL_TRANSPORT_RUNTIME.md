# Signal Transport Runtime Contract

## Scope

The signal transport runtime moves already validated version-1 wire frames from
the bounded local wire adapter to an external data-plane implementation. It is
strictly downstream of market-data ingestion, mathematical interpretation,
signal publication, epoch gating and portable encoding.

The deterministic core does not include a socket, file descriptor, network
library, remote command, authentication scheme or transport thread. Concrete
transports are injected through a fixed callback endpoint owned by the runtime
integration layer.

## Roles

There are four distinct owners:

1. the signal publisher owns native publication;
2. the wire adapter producer owns native consumption and encoding;
3. the transport pump owner pops encoded frames and invokes the endpoint;
4. the concrete transport owns its connection, buffering and external I/O.

Only the transport-pump owner may call `configureQuiescent`, `start`,
`requestDrain`, `pumpOne` or `recoverQuiescent`. Endpoint callbacks execute on
that same thread. The endpoint may delegate work internally, but that behavior
is outside the deterministic-core contract.

## Endpoint contract

`SignalTransportEndpoint` contains one opaque context pointer and four
`noexcept` callbacks: start, try-send, stop and recover. Every pointer is
mandatory. The endpoint object is an in-process integration API, not a stable C
ABI or a network protocol.

`try_send` has an all-or-none ownership rule:

- `Sent`: the endpoint has synchronously copied or otherwise taken ownership of
  the complete 104-byte frame; the pump may release its copy;
- `Backpressure`: zero bytes and no frame ownership were accepted;
- `Closed`: zero bytes were accepted and reconnect is required;
- `Faulted`: zero bytes were accepted and explicit recovery is required.

A byte-stream implementation must hide partial writes in transport-owned
storage. It must never return `Backpressure`, `Closed` or `Faulted` after
accepting only part of the supplied frame, because retrying that frame would
duplicate a prefix. External framing must preserve one complete wire frame.

## Lifecycle

The pump has five explicit states:

| State | Meaning |
| --- | --- |
| `Unconfigured` | no validated endpoint exists |
| `Stopped` | endpoint is configured but data movement is disabled |
| `Running` | normal pop and send are permitted |
| `Draining` | no new upstream production is expected; queued work is flushed |
| `Faulted` | sending is disabled until quiescent recovery succeeds |

Legal transitions are:

- `Unconfigured -> Stopped` through quiescent configuration;
- `Stopped -> Running` through successful start;
- `Running -> Draining` through a drain request;
- `Draining -> Stopped` after pending and queued frames are empty and stop
  succeeds;
- `Running|Draining -> Stopped` when the endpoint reports closed;
- `Stopped|Faulted -> Stopped` through successful quiescent recovery;
- any active state to `Faulted` when start, send, stop or recovery fails.

Invalid transitions do not call the endpoint and do not mutate pending data.

## Pump transaction

One `pumpOne` call performs bounded work:

1. reject unless lifecycle is running or draining;
2. reuse the retained frame when one exists;
3. otherwise pop at most one frame from the wire adapter;
4. call `try_send` exactly once;
5. release the retained frame only after `Sent`.

The pump contains exactly one pending-frame slot. Backpressure, closure and
transport fault preserve that slot. No later adapter frame can be popped until
the retained frame is accepted, which preserves order and prevents loss.

## Drain and shutdown

The upstream native publisher and wire-adapter producer must be stopped before
drain is requested. Without that precondition, observing an empty wire queue
does not prove that no later frame will arrive.

Clean shutdown is:

1. stop new native signal production;
2. stop or join the wire-adapter producer after its accepted native record has
   been forwarded or retained;
3. request transport drain;
4. call `pumpOne` until `DrainComplete` or a terminal fault;
5. stop or join the transport owner;
6. inspect owner-thread telemetry while quiescent.

`DrainComplete` is returned only after there is no pending pump frame, the wire
adapter is empty and the endpoint stop callback succeeds.

## Failure and recovery

Backpressure is expected flow control and does not change lifecycle. Closure
changes lifecycle to stopped and preserves the pending frame for reconnect.
Transport faults latch the pump faulted and preserve the pending frame.

Recovery is legal only while stopped or faulted and all related owners are
quiescent. Successful recovery does not discard pending data; the caller must
start again and the next pump call retries the exact retained frame. Failed
recovery leaves the pump faulted.

Changing endpoint identity is allowed only while unconfigured or stopped and
with no pending frame. The integration layer is responsible for ensuring the
old endpoint is already quiescent before replacement.

## Telemetry and complexity

Saturating owner-thread counters cover configuration, starts, sends, empty
polls, backpressure, closure, faults, drain, invalid transitions and recovery.
They add no synchronization to the transport path and must be read by the owner
or while quiescent.

Each successful call performs one bounded frame pop, one indirect callback and
constant-size state updates. There is no allocation, exception, lock, clock
read, system call or retry loop in the pump itself. Any such operation belongs
to the concrete endpoint.

## Latency baseline

The phase 52-B benchmark uses a zero-system-call endpoint that copies one fixed
frame. It isolates direct callback dispatch, successful pump send, empty poll,
retained-frame backpressure, closed-endpoint restart plus retry, and empty drain
completion. Queue preparation and lifecycle setup are outside each applicable
timed region.

Across seven exploratory unpinned arm64 runs, warmed medians were:

- 1 ns for the direct endpoint callback and frame copy;
- 18 ns for wire pop, pump state handling, callback and commit;
- 17 ns incremental median above the direct callback;
- 5-6 ns for an empty running pump;
- 3-5 ns for retry of a retained frame under continued backpressure;
- 9-10 ns for endpoint restart followed by retained-frame retry;
- 6-9 ns for empty drain completion including endpoint stop.

These numbers measure pump overhead, not real transport latency. A concrete
endpoint must be benchmarked separately with its actual buffering, system calls,
kernel path and receiver. One unpinned empty-poll p99 outlier also reinforces
that this development-host evidence is non-normative.

## Deferred transport selection

This contract intentionally does not select Unix-domain sockets, shared memory,
UDP, TCP, Aeron or another transport. Selection requires measured deployment
requirements for locality, fan-out, reliability, recovery horizon, operating
system, security boundary and acceptable copy count. A concrete implementation
must satisfy this lifecycle and ownership contract without changing the
deterministic signal core.
