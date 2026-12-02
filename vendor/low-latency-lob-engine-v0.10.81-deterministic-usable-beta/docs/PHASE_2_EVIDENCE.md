# Phase 2 Verification Evidence

## Status

Phase 2 local implementation is complete, but this is not a Nasdaq production
compatibility declaration. The conformant adapter, complete-packet simulator,
multi-session path, deterministic load expansion, and local end-to-end evidence
are implemented. Controlled raw-injection, Linux CI, and independently sourced
Nasdaq evidence remain open.

Generated traffic can prove internal protocol consistency and fault policy,
but it cannot certify compatibility with an external venue implementation.

## Implemented protocol surface

- All 23 pinned Nasdaq TotalView-ITCH 5.0 message types have exact, bounds-safe
  decoders and independent hand-built decoder fixtures.
- All 23 message types have typed simulator encoders and strict DSL commands.
- MoldUDP64 downstream data, heartbeat, end-of-session, and rerequest framing
  are implemented with sequence-overflow and length validation.
- Classic PCAP, Ethernet, bounded VLAN, IPv4, IPv6, extension-header, UDP, and
  endpoint/checksum validation are implemented.
- `lob-sim` emits deterministic PCAP, paced MoldUDP64 UDP datagrams, and
  privileged full Ethernet frames through Linux AF_PACKET or macOS BPF.
- Ordered post-encode MoldUDP64 and Ethernet mutations provide malformed-input
  campaigns without weakening the conformant encoders.
- Bounded repeat expansion advances data sequences by the exact message count
  and supports zero-delay bursts or explicit nanosecond sustained pacing.

## End-to-end evidence

`test_phase2_end_to_end` uses only public boundaries:

```text
strict DSL
  -> typed ITCH encoder
  -> MoldUDP64 encoder
  -> Ethernet/IPv4/UDP encoder
  -> classic PCAP writer
  -> production PCAP reader
  -> production network validator
  -> production MoldUDP64 parser and sequence tracker
  -> Nasdaq adapter
  -> LobEngine
```

The test proves the following cases:

| Campaign | Required observation |
|---|---|
| Market-hours, directory, add, delete | Four in-order messages decoded; engine valid |
| Heartbeat and end-of-session | Controls advertise the next data sequence, detect gaps or stale positions, and never consume a synthetic ITCH sequence |
| Duplicate, forward gap, late packet | Two duplicates, one lost message, one recovery request |
| `STOP_ON_GAP` | Gap packet and later in-order packet are not applied |
| Truncated MoldUDP64 payload | Network layer remains valid; Mold parser rejects it |
| Truncated Ethernet frame | Network validator rejects it before Mold parsing |
| Unknown framed ITCH type | Sequence is consumed, unsupported is counted, engine quarantines |
| Interleaved MoldUDP64 sessions | Two independent sequence spaces remain gap-free |
| Burst and sustained expansion | 200 expanded packets remain contiguous and valid |

The Release suite passed 38 tests on macOS with warnings treated as errors. The
simulator, DSL, PCAP, emitter, mutation, and end-to-end tests also pass under
ASan and UBSan. Build directories and generated captures are kept outside
versioned source copies.

## Known boundaries outside Phase 2

- At the Phase 2 boundary the reconstruction core still used bounded direct
  order-ID indexing. This historical limitation was removed by the Phase 3
  `v0.4.0` opaque-ID index foundation.
- Gap and invalid-state blocking are process-global in the current ingestion
  pipeline. Phase 4 moves validity, buffering, recovery, and quarantine to
  independent per-session state machines.
- Crash-safe journals, stable publication protocols, control APIs, production
  observability, and high availability belong to later roadmap phases.

## Open external closure evidence

1. Run a controlled privileged Layer 2 injection/capture smoke test on named
   macOS and Linux interfaces; record interface, platform, command, and result.
2. Run the complete build and test suite on the reference Linux x86-64 toolchain.
3. Replay a real or independently sourced Nasdaq fixture and record its source,
   specification revision, digest, legal handling constraints, and results.

These items require controlled external environments or data. Until item 3
passes, documentation must use
“Nasdaq ITCH 5.0 development adapter” rather than claim certified compatibility.
