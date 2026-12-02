# Target logical architecture

## Architectural rule

The first deployment is one process on one machine, but component contracts are
defined as if they may later cross process or host boundaries. Performance does
not justify distributing the critical reconstruction path. Feed reception,
sequence ownership, decode, and book mutation remain local to one engine
instance.

```mermaid
flowchart LR
    Input["Live / replay / simulator"] --> Adapter["Feed adapter"]
    Adapter --> Sequence["Sequence manager"]
    Sequence <--> Recovery["Recovery coordinator"]
    Sequence --> Decoder["Protocol decoder"]
    Decoder --> Core["Book reconstructor"]
    Core --> State["Authoritative state"]
    Core --> Persist["Journal and snapshots"]
    Core --> Publish["Publication"]
    Core --> ExportGate["Optional interpretation export gate"]
    Publish --> Clients["Strategies / UI / future engines"]
    ExportGate --> Kinetic["Kinetic LOB / external interpreter"]
    Adapter -. telemetry .-> Observe["Observability"]
    Sequence -. telemetry .-> Observe
    Core -. telemetry .-> Observe
    Persist -. telemetry .-> Observe
    Control["Private control API"] --> Sequence
    Control --> Persist
```

## Component contracts

### Input sources

Input sources own byte acquisition and timestamps, not market semantics. Initial
sources are live UDP, deterministic PCAP replay, and the complete-packet
simulator. Each delivers immutable frame or UDP-payload views plus source
metadata and an explicit lifetime.

### Feed adapter

The adapter binds transport and venue specifications. For Nasdaq it validates
Ethernet/IP/UDP where applicable, parses MoldUDP64 framing, identifies the exact
session, and delegates sequence decisions before decoding ITCH.

It exposes typed outcomes rather than booleans: accepted packet, filtered
traffic, malformed transport, duplicate, gap, session transition, unsupported
message, malformed message, and normalized event.

### Sequence manager

One sequence state machine exists per feed/channel/session. It owns expected
feed sequence, buffered ranges, duplicate detection, lifecycle, and validity.
It never calls network code synchronously through a generic callback on the
normal message path.

### Recovery coordinator

Recovery executes outside the normal path and supports capability-specific
providers. Initial providers are MoldUDP64 UDP rerequest and Soup-based replay.
The coordinator stages recovered messages, validates complete continuity, and
hands an ordered range back to the sequence manager atomically.

### Protocol decoder

The decoder consumes one complete venue message and returns a validated
normalized event or a typed error. It owns wire offsets, widths, endian
conversion, enum/value validation, and adapter-version compatibility. It cannot
mutate the book directly.

### Book reconstructor

The reconstructor is the sole owner of authoritative market state. It consumes
normalized events, enforces lifecycle invariants, updates order-level and
auxiliary state, and returns a transition result. It has no sockets, files,
packed protocol structs, HTTP, or logging I/O.

Its complete state is independent from output filters. Read models for BBO,
depth, orders, trades, and status are derived from the same state.

### Persistence

Persistence consumes accepted normalized transitions and coherent state images.
It defines a versioned host-independent journal, committed batch boundaries,
artifact integrity, FIFO-preserving snapshots, rotation, retention, and
deterministic replay.

Durability acknowledgement is distinct from merely enqueueing or copying bytes.
The runtime policy defines when input, state, journal, and publication may lead
or lag one another.

### Publication

Publication maps internal transitions and state views to versioned external
schemas. It owns output filtering, publication sequence, consumer replay, and
snapshot distribution. Initial transport may remain local or UDP, but schema is
never a raw C++ object layout.

The interpretation export gate is a separate local fan-out from the owner
thread. It emits copied normalized value records and owner-thread snapshots to
an external mathematical consumer. It never shares the publication SPSC ring,
never exposes live order structures, and becomes fail-closed if its bounded
ring overflows.

### Observability

Metrics, structured alerts, traces, and diagnostics consume bounded telemetry
records. Prometheus metrics and JSON logs are rendered off the hot path. Labels
are bounded. Health, readiness, data validity, durability, and publication
completeness are separate signals.

### Control API

The initial API is private and local. It supports inspection, snapshot request,
rebuild request, graceful shutdown, and bounded configuration operations. It
cannot inject or mutate market orders. Its interface is designed for later
authentication, TLS, authorization, and operator audit.

## Ownership and threading

The minimal runtime uses:

- one receive/reconstruction owner per configured partition;
- recovery workers outside the nominal path;
- one persistence owner per journal stream;
- publication workers per transport or delivery class;
- control and monitoring workers isolated from book ownership.

Queues are bounded and have explicit overflow policy. Thread pinning, scheduling,
NUMA placement, busy polling, and native instruction selection are runtime or
build concerns, never constructor side effects of domain objects.

## Interface design rules

- Domain interfaces use typed values and results, not raw wire pointers.
- Every cross-component record has an owner and documented lifetime.
- Recoverable errors are values; invariant-breaking programming errors fail
  loudly in validation builds.
- No global singleton carries mutable feed, publication, directory, or queue
  state across engine instances.
- Configuration is parsed and validated before opening sockets or persistence.
- Adapters register capabilities and schema versions explicitly.
- In-process interfaces avoid serialization overhead, but their semantics must
  be serializable without reinterpretation.

## Executable boundaries

Shared libraries currently support the first focused executables:

- `lob-live`: live reconstruction runtime (implemented, not yet
  production-certified);
- `lob-replay`: deterministic capture replay (implemented);
- `lob-engine`: compatibility launcher for the former explicit mode argument;

The following focused tools remain planned:

- `lob-sim`: complete-packet scenario generator and transmitter;
- `lob-inspect`: human-readable packet, journal, snapshot, and state inspection;
- `lob-benchmark`: isolated and end-to-end performance harnesses.

Executable separation must not duplicate decoder or transition logic.

## Future multi-machine topology

Active and standby engines independently consume the source feed and maintain
local journals. Monitoring and consumers run separately. Only one fenced leader
publishes the official stream; standby equivalence is measured through source
position and deterministic state digests.

Shared writable journals, remote book mutation, and synchronous monitoring calls
are prohibited. A future network boundary reuses versioned publication, control,
snapshot, and replay contracts established in-process.

## Future matching engine boundary

The matching engine will be a sibling component or product. It may reuse vetted
containers and numeric primitives, but not the reconstructor's event handlers.
Market observations and client commands remain different types with independent
sequences, journals, invariants, and failure policies.
