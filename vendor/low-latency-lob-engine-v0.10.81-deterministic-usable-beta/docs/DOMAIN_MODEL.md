# Domain model

## Design boundary

Venue protocols are decoded into a normalized domain model before book mutation.
The reconstruction core must not depend on packed Nasdaq wire structures,
Ethernet headers, MoldUDP64 framing, or a specific recovery transport.

The model separates four concepts that are currently easy to conflate:

1. transport packets and their delivery sequence;
2. venue market-data messages;
3. normalized state transitions;
4. externally published records and their publication sequence.

## Strong identifiers

Opaque identifiers shall not be used as memory indexes unless their protocol
contract explicitly defines a safe bounded range.

- `FeedId`: configured logical source, such as Nasdaq TotalView.
- `ChannelId`: configured partition within a feed.
- `SessionId`: exact transport session identity, scoped by feed and channel.
- `TradingDay`: venue business date associated with a session.
- `InstrumentId`: stable engine identifier, independent of daily locate codes.
- `VenueInstrumentId`: adapter-owned daily identifier such as `stock_locate`.
- `OrderId`: venue order reference treated as an opaque unsigned value.
- `MatchId`: venue match reference treated as an opaque unsigned value.
- `FeedSequence`: transport sequence within one session.
- `PublicationSequence`: sequence within one versioned output stream.
- `VenueTrackingNumber`: venue diagnostic tracking value retained independently
  from transport sequencing.

All identifier types should become distinct C++ types or validated wrappers so
that accidental cross-domain comparisons do not compile.

## Time model

The model distinguishes:

- `ExchangeTimestamp`: timestamp encoded by the venue message;
- `CaptureTimestamp`: time attached by capture or receive infrastructure;
- `ReceiveTimestamp`: local arrival time at the adapter;
- `ProcessTimestamp`: optional instrumentation time for a pipeline stage;
- `TradingDay`: date needed to interpret a time since midnight.

Nasdaq ITCH timestamps are six-byte unsigned nanoseconds since midnight. They
must be decoded without assuming natural alignment and combined with an explicit
trading day only where an absolute timestamp is required.

No floating-point type is permitted for authoritative timestamps.

## Price and quantity model

Authoritative prices are integers paired with scale metadata. The internal
representation must preserve every digit supplied by an adapter and must not use
floating point in state transitions, comparisons, persistence, or publication.

A normalized price consists conceptually of:

- signed or unsigned integer mantissa;
- decimal scale or tick definition;
- currency or value-domain metadata when applicable.

The Nasdaq adapter initially emits Price(4) values as integer units of 1/10,000.
The generic model must not hard-code that scale globally because future feeds or
message types can use different scales.

Quantities are non-negative integers. Adapter validation must reject values that
cannot be represented by the domain quantity type. Narrowing to a venue field
width is allowed only at a wire boundary with explicit range validation.

## Instrument model

Instrument state includes at least:

- stable engine identifier;
- venue and feed identity;
- current venue instrument identifier;
- symbol and relevant directory metadata;
- price scale and quantity constraints;
- trading state and operational state;
- source session and trading day;
- last trade and cumulative statistics where defined;
- state-validity status.

Daily venue locate codes are adapter lookup keys. They are not stable instrument
identities and must be rebuilt from directory messages for each session or day.

## Order model

Each active displayed order includes:

- opaque venue order ID;
- stable instrument ID;
- side;
- limit price;
- remaining displayed quantity;
- time-priority token derived from accepted feed order;
- optional attribution metadata;
- originating feed/session identity where needed for diagnostics.

An order is active from an accepted add until full execution, full cancellation,
deletion, or replacement. Replacement removes the original order and creates a
new order with new time priority according to the adapter's venue semantics.

## Book model

Each instrument has independent bid and ask ladders. Price priority is descending
for bids and ascending for asks. Orders at the same price retain accepted feed
order, including across snapshot and restart.

The authoritative book is order-level. Aggregated price levels and BBO are
derived views. Publication configuration can suppress a derived view but cannot
change the authoritative representation.

## Normalized event categories

The generic model requires events for:

- session lifecycle and system events;
- instrument directory and metadata updates;
- trading and operational status;
- add order, attributed add, execution, execution with price, cancel, delete,
  and replace;
- non-cross trade, cross trade, broken trade, and auction information;
- imbalance and reference-price information;
- regulatory and market-wide status messages;
- adapter extensions represented without corrupting known state.

Every normalized event carries source identity, feed sequence, exchange time,
venue instrument identity, venue tracking number, event type, and validated
payload when those source fields exist. Events affecting no book state remain
part of the complete feed history and may update auxiliary state.

The implemented vocabulary also preserves full directory classification,
market-participant position, circuit-breaker thresholds, IPO quoting periods,
auction collars, operational halts, execution printability, NOII price
variation, and direct-listing price discovery. These are authoritative
auxiliary state even though most do not mutate displayed orders.

## Sequence domains

`FeedSequence` belongs to exactly one `(FeedId, ChannelId, SessionId)` tuple.
It proves transport continuity and must never be reused as a global engine event
sequence.

`PublicationSequence` belongs to a named output stream and orders records emitted
by the engine. It supports replay and consumer gap detection. Publication
sequence cannot prove that the upstream feed was complete; the associated state
validity and source sequence must therefore be published as metadata.

Journal records require their own durable framing and may store both sequence
domains. A journal offset is not itself a sequence number.

## State validity

Validity is explicit and scoped. Required states are:

- `INITIALIZING`: directory or recovery state is not yet complete;
- `VALID`: all required source messages are continuous and applied;
- `RECOVERING`: a gap exists and recovery is in progress;
- `QUARANTINED`: authoritative reconstruction cannot continue;
- `REBUILDING`: a complete replacement state is being assembled;
- `CLOSED`: the session has ended and is immutable.

Validity may exist at feed, channel, session, and instrument granularity. The
initial implementation may conservatively quarantine a whole session, but its
interfaces must preserve the scope so later adapters can isolate failures.

## Publication model

Publication uses explicit schemas separate from in-memory structures. Records
must define magic, schema version, record type, byte order, length, stream ID,
publication sequence, source identity, source sequence, validity, and integrity
information where appropriate.

Never transmit a C++ object representation directly as the protocol contract.
Alignment, enum representation, host endianness, and reserved bytes are
implementation details and cannot define cross-process compatibility.

## Persistence model

Persistence contains:

- an append-only, versioned event journal with committed boundaries;
- versioned complete snapshots preserving every reconstruction invariant;
- metadata binding artifacts to feed, session, trading day, schema, and sequence;
- strong integrity verification for complete artifacts;
- upgrade rules allowing supported older schemas to be read or migrated.

An artifact is either verified and usable or explicitly rejected. Recovery must
not silently skip invalid records and present the resulting state as valid.

## Future matching domain

The future matching engine may reuse memory pools, intrusive queues, fixed-point
values, and selected price-ladder primitives. It must define separate types for
client commands, acknowledgements, rejects, executions, risk decisions, and its
own authoritative sequence.

Normalized market-data events are observations. Matching commands are intents.
They must never share one event type or one state-transition handler merely
because some fields look similar.
