# Interpretation publication bridge

Version `v0.10.7-phase-6-gate-transport-bridge` connects the owner-side
`InterpretationExportGate` to the local Unix-domain publisher through the
versioned protocol. It is an explicit pump rather than a hidden callback in
the book mutation path.

## Publication order

`InterpretationPublicationBridge::service()` services the non-blocking
publisher and observes client generations. Every newly accepted client starts
behind a snapshot barrier. The caller must then invoke `publish_snapshot()` on
the authoritative owner thread. Once it succeeds, `pump_events()` can publish
live records.

The snapshot sequence is:

1. discard records retained from the previous client generation;
2. write `SnapshotHeader`, instrument records, order records, and
   `SnapshotEnd` directly to the connected client;
3. publish the gate's `SnapshotReady` control marker as the first live control
   event, preserving its kinetic sequence;
4. consume that marker from the gate and reset the gate boundary;
5. allow subsequent live events through `pump_events()`.

Keeping `SnapshotReady` on the wire is intentional. The marker consumes a
kinetic sequence in the export gate, so dropping it would create a false gap
between the snapshot and the next event. The client therefore observes exact
continuity from the snapshot anchor through the marker and into live data.

## Failure behavior

The bridge never blocks the authoritative engine on a client. A missing client,
encoding failure, transport failure, incomplete snapshot, or backpressure
disconnect leaves `snapshot_required()` true. The caller must establish a new
client generation and publish another complete snapshot before resuming live
publication.

Records already queued before a new client was accepted are deliberately
discarded because the snapshot supersedes that old generation. The discard is
counted in `records_discarded_before_snapshot`; it is not treated as an
authoritative book mutation.

Version `v0.10.8-phase-6-runtime-transport-integration` wires the bridge into
`lob-live` and `lob-replay` only when `interpretation_export.enabled = true` and
`transport = unix_stream`. The existing `spsc`/`in_process_spsc` configuration
remains unchanged. Runtime control/replay loops service the non-blocking
endpoint, publish a snapshot for new clients, drain the gate, and export
transport counters through Prometheus. A Unix stream is rejected at startup
unless snapshot publication is enabled, because a client must never enter
live mode without an authoritative snapshot.
