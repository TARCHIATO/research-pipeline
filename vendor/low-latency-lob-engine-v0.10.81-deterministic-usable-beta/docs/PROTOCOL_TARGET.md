# Protocol target

## Compatibility target

The first adapter targets Nasdaq TotalView-ITCH 5.0 market data carried by
MoldUDP64. This document records the implementation contract; the official
specifications remain authoritative.

Before implementation begins, the project shall archive or otherwise identify
the exact specification revision used by a release and record its SHA-256
digest. Nasdaq retains the `5.0` product version while revising the document, so
the version label alone is not a sufficient compatibility identifier.

References accessed on 2026-08-13:

- [Nasdaq TotalView-ITCH 5.0 specification](https://classic.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHSpecification.pdf)
- [Nasdaq MoldUDP64 specification](https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/moldudp64.pdf)

Exact document sizes, revisions, and SHA-256 identities are pinned in
[`SPECIFICATIONS.md`](SPECIFICATIONS.md). The source PDFs are not redistributed.

## Layer contract

The adapter boundary is layered as follows:

```text
captured or received frame
  -> Ethernet/VLAN/IP/UDP validation
  -> MoldUDP64 packet validation
  -> per-session sequence and recovery
  -> exactly one length-delimited ITCH message
  -> Nasdaq decoder and semantic validation
  -> normalized domain event
```

No downstream layer may guess or reconstruct framing discarded by an upstream
layer. The normalized domain event contains source metadata but no pointer into
the receive buffer.

## Nasdaq ITCH common header

ITCH integer fields are unsigned big-endian values unless the specification
states otherwise. Alpha fields are ASCII, left-justified, and right-padded with
spaces. Common stock-related message fields begin with:

| Field | Offset | Width |
| --- | ---: | ---: |
| Message type | 0 | 1 byte |
| Stock locate | 1 | 2 bytes |
| Tracking number | 3 | 2 bytes |
| Timestamp | 5 | 6 bytes |

The timestamp is nanoseconds since midnight. A six-byte decode helper must read
it explicitly; a native 64-bit field is not wire-compatible.

The current implementation's four-byte stock locate and eight-byte timestamp
are intentionally classified as non-conformant legacy synthetic layouts. They
must not remain under Nasdaq type names after the conformant adapter is added.

## Price and symbol representation

Price fields are unsigned fixed-point integers with the precision specified for
that field. Nasdaq Price(4) values have four implied decimal places; Price(8)
values have eight. Conversion to floating point is forbidden in authoritative
state and protocol tests.

Stock symbols are fixed-width, space-padded ASCII. Internal identity cannot rely
solely on reinterpretation of eight bytes as a host-endian integer. The adapter
normalizes symbols and daily stock locate mappings explicitly.

## Message coverage

The first production-compatible adapter must recognize every message type in the
pinned specification, including messages that do not alter displayed orders.
The required categories include:

- system events (`S`);
- stock directory and administrative state (`R`, `H`, `Y`, `L`);
- market-wide circuit breaker state (`V`, `W`);
- IPO quoting and auction collar state (`K`, `J`);
- operational halts (`h`);
- adds with and without attribution (`A`, `F`);
- executions with and without explicit execution price (`E`, `C`);
- cancellations, deletions, and replacements (`X`, `D`, `U`);
- non-cross and cross trades (`P`, `Q`);
- broken trades (`B`);
- net order imbalance information (`I`);
- retail interest (`N`);
- direct-listing price discovery messages defined by the pinned revision.

The exact inventory, lengths, field constraints, and effective-date additions
shall be represented in adapter metadata and compile-time tests rather than
maintained only in prose.

An unsupported message type consumes its MoldUDP64 sequence when framing is
valid, increments a dedicated metric, and follows the configured compatibility
policy. It must never be misreported as a malformed known message.

## Semantic requirements

The decoder must preserve distinctions required by downstream state:

- executions with price retain printable status, match number, and execution
  price while reducing displayed quantity using the referenced order;
- non-cross trades update trade history and statistics but do not remove a
  displayed order merely because an order reference-shaped field exists;
- cross trades do not mutate displayed orders;
- broken trades reverse or annotate the relevant trade/statistical state
  according to the defined model, without recreating displayed liquidity;
- replacement inherits side, instrument, and attribution from the original,
  while receiving new quantity, price, ID, and time priority;
- all administrative and auction messages are retained even when they do not
  affect BBO.

## MoldUDP64 downstream packets

All MoldUDP64 numeric fields are big-endian. A downstream header is exactly 20
bytes:

| Field | Offset | Width |
| --- | ---: | ---: |
| Session | 0 | 10 bytes |
| First sequence number | 10 | 8 bytes |
| Message count | 18 | 2 bytes |

Each message block contains a two-byte big-endian length followed by that many
message bytes. The first message uses the header sequence and subsequent
messages increment it by one.

A message count of zero is a heartbeat. A count of `0xffff` is end of session.
Both carry the next expected sequence in the header and must participate in
session health checks without being decoded as ITCH.

Validation must reject truncated headers, truncated length prefixes, blocks
extending past the UDP payload, arithmetic overflow, and unexpected trailing
bytes unless a pinned protocol revision explicitly permits padding.

## MoldUDP64 retransmission

The standard UDP request packet also uses the 20-byte session/sequence/count
layout. It requests a first missing message and a bounded count. Responses are
normal downstream packets delivered by unicast and pass through the same packet,
sequence, and ITCH validation path as multicast data.

A server may return fewer messages than requested because the response must fit
one packet. The recovery coordinator must therefore continue requesting the
remaining range until it is complete, times out, or reaches a configured retry
limit.

Soup-based recovery is a separate adapter capability. It must not be described
as the MoldUDP64 UDP rerequest protocol, and recovered payloads must still carry
verified source sequence identity before application.

## Session lifecycle

Session identity is the exact 10-byte MoldUDP64 value plus configured feed and
channel. Trimming spaces for display must not change equality semantics.

Startup behavior is explicit:

- a configured expected session mismatch is fatal or quarantined according to
  deployment policy;
- discovery mode may accept the first session only while `INITIALIZING`;
- restart uses persisted session and next expected feed sequence;
- heartbeats advertise liveness and next expected sequence;
- end-of-session closes the sequence domain after outstanding recovery;
- a different session begins a new domain and cannot silently reset the old
  tracker.

ITCH system events define trading-day lifecycle inside the transport session.
The adapter shall process Start of Messages, system and market hours transitions,
End of System Hours, and End of Messages. Deletes and broken trades permitted by
the specification after End of System Hours remain valid until End of Messages.

## Capture support

The reference replay format is classic PCAP with explicit validation of magic,
byte order, timestamp resolution, captured length, original length, snap length,
and Ethernet link type. PCAPNG may be added as a separate reader.

Packet parsing shall validate Ethernet, bounded VLAN stacks, IPv4 or IPv6 length
fields, fragmentation policy, UDP length, and configured destination/source
identity. A non-UDP frame is filtered traffic; a structurally invalid target
frame is a data-quality error. Metrics must distinguish them.

## Conformance fixtures

The test suite requires:

- one golden byte array per known ITCH message type;
- exact positive and one-byte-short length tests;
- min/max field-value tests;
- common-header offset assertions;
- full MoldUDP64 packets containing zero, one, and multiple ITCH messages;
- UDP rerequest and partial-response scenarios;
- multiple independent sessions;
- full Ethernet/VLAN/IPv4 and Ethernet/IPv6 frames;
- malformed length and overflow cases;
- a deterministic state digest for complete scenario replay.

The packet simulator must use the same declarative field definitions as the
conformance tests where practical, but decoder tests must include independently
constructed golden bytes to avoid validating an encoder against itself.

## Compatibility declaration

The adapter may be called `nasdaq_itch50` during development. A release may be
declared Nasdaq TotalView-ITCH 5.0 compatible only when:

1. all pinned message types and lengths are implemented;
2. independent golden fixtures pass;
3. full-session lifecycle and recovery tests pass;
4. unknown and malformed input policies are demonstrated;
5. a real or independently sourced certification capture has been replayed;
6. the specification revision, digest, platform, and test evidence are recorded.

## Approved Phase 2 policies

- Every pinned message type is decoded and retained for sequence correctness;
  authoritative book reconstruction is initially filtered to common stocks and
  ETPs while preserving administrative state for the complete feed.
- An unknown, correctly framed ITCH type consumes its sequence and quarantines
  authoritative live state. Explicit exploratory replay may skip it only while
  marking all resulting output invalid.
- The synthetic legacy adapter remains test-only. Normal live, replay, and new
  integration paths use the conformant Nasdaq adapter.
- Authoritative source configuration requires feed ID, channel ID, trading day,
  and the exact ten-byte MoldUDP64 session identity.
- The simulator emits correct network checksums. Authoritative replay validates
  them; an explicit non-authoritative mode may accept captures affected by NIC
  checksum offload.
- The simulator provides deterministic complete-packet PCAP output, MoldUDP64
  UDP emission, and privileged raw Ethernet Layer 2 injection. Raw injection
  checks platform support, interface identity, and privileges before opening
  the transmitter and never silently falls back to UDP.
- Scenario input uses a strict deterministic text DSL backed by the same typed
  C++ encoder API. Independent decoder golden fixtures are not generated by
  that encoder.
