# Diagrams

> Status: these diagrams describe the current prototype. The approved target
> boundaries are defined in [`LOGICAL_ARCHITECTURE.md`](LOGICAL_ARCHITECTURE.md).

This document describes the current uncommitted architecture of
`low-latency-lob-engine`. The diagrams use Mermaid and are intentionally
split between the normal hot path and exceptional/control paths.

## 1. Global view

The engine has one state-mutating book path. Publication, persistence,
multicast, snapshots and recovery are separated from that path by explicit
interfaces or SPSC rings.

```mermaid
flowchart LR
    Feed[Exchange market-data feed]
    Capture[PCAP or live UDP capture]
    Decode[Ethernet/IP/UDP parser\nVLAN, IPv4/IPv6, extensions]
    Mold[MoldUDP64 de-framer]
    Seq[Per-session sequence tracker]
    Itch[Legacy synthetic adapter]
    Normalized[NormalizedEvent]
    Engine[LobEngine\nsingle writer per book]
    State[OrderPool + bounded opaque-ID index\nPriceBook + instrument cache]
    Events[BookEvent]
    Ring[(PublicationRing\nSPSC boundary)]
    Publisher[BookPublisher]
    Journal[MmapAppendWriter\nappend journal]
    Multi[MmapEventReader /\nmulticast ring]
    UDP[UdpMulticastPublisher]
    Consumers[Downstream consumers]
    Snapshot[BookSnapshotFile\nchecksum + atomic rename]
    Metrics[Metrics\nPrometheus text]
    Recovery[SoupTCP recovery\nexceptional gap path]

    Feed --> Capture --> Decode --> Mold --> Seq --> Itch --> Normalized --> Engine
    Engine --> State
    Engine --> Events --> Ring --> Publisher
    Publisher --> Journal
    Publisher --> Multi --> UDP --> Consumers
    Engine -. snapshot state .-> Snapshot
    Engine -. aggregate counters .-> Metrics
    Seq -. gap: session + missing range .-> Recovery
    Recovery -. replay messages through same adapter .-> Itch
```

## 2. Packet-to-book hot path

This is the low-latency path. It is allocation-free in the steady state after
the small session registry and engine storage have been warmed up. A single
MoldUDP64 datagram can contain multiple ITCH messages; sequence tracking and
decoding happen once per contained message.

```mermaid
sequenceDiagram
    participant P as PcapReader / Live receiver
    participant N as extract_udp_payload
    participant M as MoldUDP64
    participant S as MultiSessionSequenceTracker
    participant A as LegacySyntheticItchAdapter
    participant N as NormalizedEvent
    participant E as LobEngine
    participant R as PublicationRing

    P->>N: Raw Ethernet frame

    alt Invalid packet
        N-->>P: Return false (skip frame)

    else Valid UDP
        N->>M: UDP payload
        M->>M: Validate header and iterate messages

        loop Each ITCH message

            M->>S: Session, sequence, message view

            alt Duplicate
                S-->>M: Drop duplicate

            else In order
                S->>A: Decode message

            else Gap recovered
                S->>A: Replay missing messages
                S->>A: Decode current message

            else Gap not recovered
                S->>A: Best-effort decode or STOP_ON_GAP

            end

            A->>N: Typed decode outcome
            N->>E: apply(normalized event)
            E->>E: Update order pool, order map and price book
            E->>R: Publish BookEvent

        end
    end
```

## 3. ITCH event to order-book state

`LobEngine` is the only component that mutates the live order state. The
order map provides lookup by exchange order id; the stable pool recycles order
storage; the price book preserves FIFO priority at each price level.

```mermaid
flowchart TD
    Msg[One decoded ITCH message]
    Kind{Message type}
    Add[Add A/F]
    Exec[Execute E]
    Cancel[Cancel X]
    Delete[Delete D]
    Replace[Replace U]
    Trade[Trade / cross-trade]
    State[Trading state / stock directory]
    Lookup[Bounded opaque-ID lookup]
    Pool[OrderPool\n    allocate or recycle]
    Book[PriceBook\n    bid/ask levels + FIFO queues]
    Instrument[Instrument cache\n    dense stock_id]
    Event[BookEvent publication]

    Msg --> Kind
    Kind --> Add --> Pool
    Kind --> Exec --> Lookup
    Kind --> Cancel --> Lookup
    Kind --> Delete --> Lookup
    Kind --> Replace --> Lookup
    Kind --> Trade --> Instrument
    Kind --> State --> Instrument
    Add --> Book
    Exec --> Book
    Cancel --> Book
    Delete --> Book
    Replace --> Pool
    Pool --> Book
    Lookup --> Pool
    Book --> Event
    Instrument --> Book
    Trade --> Event
    State --> Event
```

## 4. Gap detection and recovery

Each MoldUDP session has an independent sequence space. Recovery is not part
of the normal UDP path: it is invoked only when `seq > expected_seq`. Replayed
messages use the same adapter and normalized apply path as live messages,
avoiding a second state-transition implementation.

```mermaid
stateDiagram-v2
    [*] --> Uninitialized
    Uninitialized --> InOrder: first message\nset expected_seq
    InOrder --> InOrder: seq == expected\napply and increment
    InOrder --> Duplicate: seq < expected\ndrop retransmission
    InOrder --> GapDetected: seq > expected
    GapDetected --> RecoveryRequest: request replay(session,\nexpected, missing)
    RecoveryRequest --> Recovered: SoupTCP returns all missing messages
    RecoveryRequest --> Unrecovered: replay unavailable or failed
    Recovered --> InOrder: replay through decoder\nthen accept live message
    Unrecovered --> BestEffort: APPLY_AND_MARK_INVALID
    Unrecovered --> Blocked: STOP_ON_GAP
    BestEffort --> InOrder: resync expected to seq + 1
    Blocked --> Blocked: skip subsequent messages
    Duplicate --> InOrder: next message
```

## 5. Publication, persistence and multicast fan-out

The engine does not block on disk or network consumers. The archiver assigns
the global journal sequence, writes the event first, then tries to enqueue it
for multicast. A multicast drop is counted independently and does not undo the
archived event.

```mermaid
flowchart LR
    E[LobEngine] --> R[(PublicationRing)]
    R --> A[Archiver thread\n    single sequence authority]
    A --> Seq[Assign global seq_no]
    Seq --> J[MmapAppendWriter\n    journal append]
    Seq --> MR[(Multicast ring)]
    MR --> M[Multicast thread]
    M --> U[UdpMulticastPublisher]
    U --> C[Consumers]
    MR -. full .-> Drop[Count multicast drop]
    R -. full .-> Compromised[Mark publication stream compromised]
    J --> Durable[Restart/replay source]
```

## 6. Restart and state reconstruction

The snapshot is a versioned image of instruments and active orders. Its stored
journal sequence defines the cut-over point: replay starts strictly after it,
and the journal reader rejects invalid format, truncation or sequence gaps.

```mermaid
flowchart TD
    Start[Process restart]
    Snapshot[Newest snapshot]
    ValidateSnap{Magic, version, size\nand checksum valid?}
    Restore[Restore instruments and active orders]
    Seq[Read snapshot journal_sequence]
    Journal[LOBEVT1 mmap journal]
    ValidateJournal{Format and sequence\ncontinuity valid?}
    Replay[Replay events with\nseq > snapshot_sequence]
    Ready[Coherent reconstructed book]
    Quarantine[Quarantine failed artifact\nand rebuild from live feed]

    Start --> Snapshot --> ValidateSnap
    ValidateSnap -->|yes| Restore --> Seq --> Journal --> ValidateJournal
    ValidateSnap -->|no| Quarantine
    ValidateJournal -->|yes| Replay --> Ready
    ValidateJournal -->|no| Quarantine
```

## 7. Operational thread and ownership model

The important ownership rule is that only the feed/book thread mutates book
state. The publication workers consume immutable `BookEvent` values. CPU
pinning and real-time scheduling are setup concerns for the processing and
publication threads, not additional data-flow stages.

```mermaid
flowchart TB
    subgraph FeedThread[Feed / book thread - single writer]
        Receive[Receive packet]
        Decode[Frame + sequence + ITCH decode]
        Mutate[Mutate LobEngine state]
        Publish[Push immutable BookEvent]
        Receive --> Decode --> Mutate --> Publish
    end
    subgraph ArchiveThread[Archiver thread]
        Archive[Assign seq + append mmap journal]
    end
    subgraph MulticastThread[Multicast thread]
        Send[Send archived event over UDP]
    end
    subgraph ControlPath[Control / operations]
        Recovery[SoupTCP replay]
        Snapshot[Snapshot write/restore]
        Metrics[Prometheus metrics]
    end

    Publish --> Archive
    Publish --> Send
    Decode -. exceptional gap .-> Recovery
    Mutate -. coherent state image .-> Snapshot
    Mutate -. counters .-> Metrics
```

## Reading guide

- Diagram 1 is the component map.
- Diagram 2 is the per-packet/per-message execution flow.
- Diagram 3 explains how an ITCH event changes the book.
- Diagram 4 covers the only path that can leave the nominal sequence flow.
- Diagram 5 shows why persistence is ordered before multicast delivery.
- Diagram 6 describes restart correctness and journal cut-over.
- Diagram 7 makes thread ownership and isolation explicit.
