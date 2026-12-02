# Product scope

## Purpose

`low-latency-lob-engine` is a deterministic, order-level market-data book
reconstructor. Its primary responsibility is to consume an ordered market-data
feed, validate transport and protocol continuity, reconstruct authoritative
in-memory market state, and expose that state to downstream consumers.

The first production adapter targets Nasdaq TotalView-ITCH 5.0 transported by
MoldUDP64. The domain model must remain independent from Nasdaq so that later
adapters can normalize other feeds without changing the reconstruction core.

The first supported asset scope is US equities and exchange-traded funds
represented by the selected Nasdaq feed. Futures, options, digital assets,
foreign exchange, and order-entry protocols are outside the initial scope.

## Product identity

The product is a market-data reconstructor, not a matching engine. It mirrors
events produced by an external venue. It does not accept client orders, decide
matches, assign execution priority, generate venue trades, or perform pre-trade
risk checks.

A future matching engine may share low-level storage and price-book primitives,
but it will remain a separate domain with separate commands, validation,
journaling, state transitions, and external guarantees.

## Primary capabilities

The reconstructor shall:

- ingest complete Ethernet/IP/UDP/MoldUDP64 packets from live and replay inputs;
- track independent sequence spaces for multiple feed sessions or channels;
- detect duplicates, gaps, malformed messages, and session transitions;
- recover missing messages automatically when an approved recovery transport is
  available;
- decode every message type defined by the selected ITCH specification, even
  when a message does not mutate the displayed book;
- normalize venue-specific data into stable internal domain events;
- maintain individual active orders and strict price/time priority;
- maintain instrument metadata, trading state, trades, auction information, and
  other feed state required by the specification;
- retain complete internal state regardless of the configured publication view;
- produce versioned events, snapshots, and replay data for consumers;
- persist sufficient state to recover deterministically after process or machine
  failure;
- expose health, readiness, data-quality, recovery, throughput, latency, memory,
  and durability telemetry outside the critical path.

## Outputs

The internal state is always complete. Configuration controls only which views
are published; disabling an output must never remove state required for a later
snapshot, query, replay, or output reconfiguration.

Supported publication views will include:

- best bid and offer;
- aggregated depth by price level;
- full depth by individual order;
- normalized market-data events;
- trades and auction results;
- instrument and trading-status events;
- complete state snapshots;
- replay streams beginning at a requested publication sequence.

Publication is downstream of reconstruction. A slow or disconnected consumer
must not mutate market state. If an official publication cannot remain complete,
the affected stream is marked compromised and must not silently continue as an
authoritative stream.

## Operating modes

The same reconstruction semantics apply in every mode:

- `live`: receive multicast packets and use configured recovery services;
- `replay`: process a finite capture deterministically without wall-clock timing;
- `simulation`: generate specification-conformant complete packets and inject
  deterministic faults or load profiles;
- `inspect`: decode journals, snapshots, packets, and state for operators;
- `benchmark`: measure explicitly selected stages without changing semantics.

These modes may initially execute in one process. Logical interfaces must not
assume co-location so they can later become process or network boundaries.

## Simulator scope

The simulator is a first-class test input, not an alternate internal event
generator. It shall emit complete Ethernet/IP/UDP/MoldUDP64/ITCH packets and
support deterministic seeds and scenario descriptions.

Required scenarios include nominal traffic, multiple sessions, heartbeats,
session termination, duplicate packets, sequence gaps, out-of-order packets,
retransmission, truncated frames, invalid lengths, malformed messages, unknown
message types, burst traffic, and sustained high load.

Synthetic traffic must be clearly identified. Passing synthetic tests does not
constitute feed certification; official or independently captured golden data is
required before declaring the Nasdaq adapter production compatible.

## Initial consumers

The first external consumers are expected to be trading strategies,
visualization tools, historical analysis, validation tools, and future engines.
The future matching engine is a consumer or sibling domain, never an implicit
mode of the reconstructor.

## Deployment direction

The initial deployment remains a single machine with logical component
separation. The intended production topology later adds independent active and
standby reconstructors, external monitoring, and remote consumers while keeping
feed ingestion, decoding, sequencing, and book mutation local to each engine.

## Explicit non-goals for the initial product

- accepting or routing client orders;
- simulating matching or exchange execution rules;
- multi-venue consolidated-book arbitration;
- distributed mutation of one book across machines;
- exactly-once delivery over an unreliable consumer transport without a replay
  protocol;
- supporting asset classes not represented by the initial adapter;
- claiming production compatibility based only on generated captures;
- optimizing an implementation whose correctness invariants are not proven.

## Success criteria

The initial reconstructor is complete when it can:

1. decode a conformant Nasdaq TotalView-ITCH 5.0 session byte-for-byte;
2. reconstruct the expected order-level state and all required auxiliary state;
3. prove sequence and state validity per session;
4. quarantine data after unrecoverable loss instead of publishing it as valid;
5. restart from a verified snapshot and journal without changing FIFO priority;
6. expose versioned events, snapshots, and replay to independent consumers;
7. pass golden, fuzz, sanitizer, crash, network, soak, and performance tests;
8. meet documented latency, jitter, throughput, recovery, and durability targets
   on the reference Linux x86-64 platform.

## Authoritative references

- [Nasdaq TotalView-ITCH 5.0 specification](https://classic.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification.pdf)
- [Nasdaq MoldUDP64 specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/moldudp64.pdf)

The adapter implementation must record the exact revision date and checksum of
the specification used for each compatibility release.
