# Signal Transport Selection

## Decision scope

The first concrete endpoint is a local, connected Unix-domain datagram socket.
This is a reference deployment endpoint for one host and one downstream
consumer. It does not replace the internal SPSC queues and is not a remote
control channel.

The runtime integration layer creates, addresses, authorizes and connects the
socket. The Kinetic endpoint receives only a preconnected descriptor. Path
ownership, filesystem permissions, peer identity and process supervision remain
outside the deterministic signal library.

## Selection criteria

The initial endpoint must provide:

- local-host isolation;
- preservation of one 104-byte wire frame as one message;
- all-or-none nonblocking send semantics;
- explicit backpressure without producer blocking;
- bounded work per pump call;
- descriptor replacement without losing the pump's retained frame;
- no transport-specific dependency in signal generation or encoding.

## Alternatives

| Transport | Message boundary | Copy profile | Recovery complexity | Initial decision |
| --- | --- | --- | --- | --- |
| In-process SPSC | native | lowest | low | already used internally |
| POSIX shared memory | explicit | low | high lifecycle burden | deferred |
| Unix datagram | native | kernel copies | moderate | selected reference endpoint |
| Unix stream | external framing | kernel copies | partial-write state required | rejected initially |
| UDP loopback | native | kernel copies | loss and security surface | deferred |
| TCP | stream | kernel copies | reconnect and duplicate handling | rejected locally |

Unix datagrams match the pump's all-or-none frame-ownership contract directly.
They avoid stream prefix duplication after partial writes and keep connection,
addressing and authorization in the runtime layer. Shared memory may eventually
replace this endpoint when measured throughput or copy budgets justify its more
complex ownership and reclamation protocol.

## Descriptor contract

`UnixDatagramSignalEndpoint` duplicates a caller-supplied descriptor and never
borrows its lifetime. The source must be:

- `AF_UNIX`;
- `SOCK_DGRAM`;
- connected to one peer.

The duplicate is forced nonblocking and close-on-exec. Platforms exposing
`SO_NOSIGPIPE` also enable it; sends use `MSG_NOSIGNAL` where available.
Replacement is transactional and legal only while the endpoint is stopped.

The endpoint deliberately does not call `socket`, `bind`, `connect`, `accept`
or manipulate a path. Those operations involve deployment identity and policy,
and therefore belong to the runtime integration layer.

## Send dispositions

One send attempts exactly 104 bytes:

- complete datagram: `Sent`;
- `EAGAIN`, `EWOULDBLOCK`, `ENOBUFS` or interrupted zero-consumption call:
  `Backpressure`;
- disconnected or refused peer: `Closed`;
- partial datagram or any other error: `Faulted`.

Backpressure retains endpoint and pump state. Closure stops the endpoint and
the pump preserves its pending frame. The runtime can provide a newly connected
descriptor, restart the pump and retry that exact frame. A hard endpoint fault
requires descriptor replacement before endpoint recovery can succeed.

## Limitations

- Datagram delivery is not acknowledged by the receiver application.
- Kernel acceptance does not prove downstream semantic application.
- There is no fan-out, replay journal or resend window.
- Socket credentials and path permissions are runtime responsibilities.
- Target-host socket-buffer sizing and latency qualification remain required.
- This endpoint is Unix-only and is not part of a portable library ABI.

These limitations are acceptable for the first local reference endpoint but
must be revisited before using the transport as a trading-critical publication
boundary.

## Latency benchmark contract

`bench_unix_datagram_signal_transport` measures the concrete endpoint with a
connected `socketpair(AF_UNIX, SOCK_DGRAM)` and an exact 104-byte wire frame. It
reports separate distributions for:

- endpoint callback plus one nonblocking `send` syscall;
- wire-queue pop, pump dispatch and one nonblocking `send` syscall;
- one nonblocking `recv` syscall;
- one nonblocking `recv` followed by full wire decoding and validation;
- a send retry against a saturated socket buffer;
- quiescent descriptor duplication, pump restart, retained-frame retry and
  receive after peer replacement.

Receiver drainage and producer preparation stay outside timed send batches.
Socket creation and failed-peer detection stay outside the timed replacement
sample. Results are exploratory host measurements: the benchmark does not pin
threads, isolate CPUs, control power states or represent the target deployment
topology. It validates path composition and exposes costs; it is not a release
latency gate.
