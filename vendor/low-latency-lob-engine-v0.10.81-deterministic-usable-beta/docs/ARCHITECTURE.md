# Current implementation architecture

> Status: this document describes the existing prototype, not the approved
> production target. See [`LOGICAL_ARCHITECTURE.md`](LOGICAL_ARCHITECTURE.md),
> [`INVARIANTS.md`](INVARIANTS.md), and [`ROADMAP.md`](ROADMAP.md) for the target
> architecture and migration plan.

The hot path is single-writer per book: MoldUDP packets are framed and
validated, each session has its own sequence tracker, ITCH is decoded without
unaligned loads, and `LobEngine` mutates stable order/book storage. The
publication ring is a separate SPSC boundary; persistence and multicast
delivery cannot mutate book state.

Recovery is off the normal path. A gap invokes SoupTCP with the session and
first missing sequence. Recovered messages return through the decoder callback,
preserving one state-transition implementation.

Snapshots are versioned state images containing instruments and active orders.
The writer uses a temporary file followed by atomic rename. Journal replay
starts strictly after the snapshot sequence and validates continuity before
applying records, giving operations a deterministic cut-over point.

Metrics are opt-in. The default release engine performs no metrics atomics on
each order update; a control path publishes aggregate counters in Prometheus
text format.
