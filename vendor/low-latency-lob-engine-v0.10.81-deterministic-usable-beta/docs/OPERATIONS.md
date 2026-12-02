# Operations

> Status: these procedures cover the current prototype runtime. They are not a
> production runbook until the correctness, crash-recovery, security, and
> certification gates in [`ROADMAP.md`](ROADMAP.md) are complete.

`lob-live` and `lob-replay` expose three local HTTP probes through their shared
runtime library:

- `/healthz`: process liveness; returns `503` after a fatal runtime or durability error.
- `/readyz`: serving readiness; returns `503` until the publisher and live receiver are ready, during configured session recovery, or whenever durability is lost.
- `/metrics`: Prometheus text format.

The runtime emits one-line JSON logs on stderr. Important events include
`journal_validation_failed`, `snapshot_restored_from_backup`,
`portable_persistence_startup_failed`, `normalized_event_commit_failed`,
`snapshot_checkpoint`, `gap_unrecoverable`, `watchdog_timeout`, and
`durability_lost`.

Thread placement is an explicit runtime policy. `runtime.engine_core_id`
selects the receive/reconstruction thread CPU, while `archiver_core_id` and
`multicast_core_id` select the publication workers. `engine_realtime` requests
Linux `SCHED_FIFO` for the reconstruction thread and should be enabled only
when the service has the required capability and the host has been tuned for
real-time workloads. These settings are no-ops on unsupported development
platforms; constructing a `LobEngine` never changes thread policy.

Persistence backend selection is explicit. New configurations should use
`persistence.backend = portable_v3_v2` with `sync_mode = data`. This stores the
complete normalized-event vocabulary in journal format 2 and complete engine
plus directory state in snapshot format 3. `legacy_lobevt1` is retained only
for deliberately compatible existing artifacts; no artifact is detected,
converted, or dual-written automatically.

Journal rotation with `persistence.journal_rotate_bytes` currently belongs to
`legacy_lobevt1`. Rotated files use `<journal>.segment.<12-digit-index>` and the
oldest segments are removed after `journal_retention_segments` is exceeded.
Portable configuration rejects non-zero rotation until a manifest and strict
cross-segment continuity are implemented. Both snapshot paths publish
atomically and retain `.bak.1`, `.bak.2`, etc.; portable startup validates the
primary and can then restore `.bak.1` against the same journal.

The portable catalog model and codec exist from versions 0.8.6 and 0.8.7, but
they are not operational activation. Operators must keep portable
`journal_rotate_bytes = 0`; legacy segment naming and deletion rules must not be
applied to portable journal format 2.
The isolated catalog-file publisher introduced in version 0.8.8 remains a
library verification surface. Operators must not create, edit, select, or
remove catalog files for a running engine.
Version 0.8.9 adds deterministic process-crash and returned-failure evidence;
it does not change this operational prohibition.
Manifest format 2 and catalog authority selection in versions 0.9.0 and 0.9.1
remain library-only validation surfaces and do not alter this prohibition.
The segmented scanner and replay APIs in versions 0.9.2 and 0.9.3, and the
single-file and multi-file lease work in versions 0.9.4 and 0.9.5, are
library-only evidence and must not be used as operational recovery tooling.
The segmented transactional restart entry point added in version 0.9.6 remains
under the same prohibition until runtime ownership handoff is integrated.
The retained segmented authority added in version 0.9.7 is likewise a
library-only verification surface, not an operator recovery command.
The version 0.9.8 ownership guard and active-writer handoff are also library-
only. Operators must not create, remove, rename, or replace
`<journal-base>.ownership.lock` while a process may own it.
The version 0.9.9 segmented committer remains library-only as well. Its commit
ordering evidence does not authorize portable rotation or direct operator use;
the production runtime still rejects non-zero portable rotation.
Version 0.9.10 rotation preparation does not change that prohibition. An empty
successor beside the old authority is not operator authorization to publish,
append, rename, or delete any segmented artifact.
Version 0.9.11 authority publication remains an internal verification surface;
operators must not invoke it manually or infer that portable rotation has been
activated in `lob-live` or `lob-replay`.
Version 0.9.12 adds failure evidence only. It does not authorize manual cleanup
of temporary/orphan files or non-zero portable rotation.
Version 0.9.13 adds an internal cleanup API under live committer/topology
ownership. It is not an operator command and is not wired into `lob-live` or
`lob-replay`; manual deletion and non-zero portable rotation remain prohibited.
Version 0.9.14 adds internal retained-backup pruning with a full primary restart
gate and cross-suffix authority protection. It is still not an operator command;
operators must not infer authority from `.bak.N` suffixes or delete retained
artifacts manually.
Version 0.9.15 adds internal compact-catalog publication. It does not authorize
manual catalog rewriting or segment deletion, and remains disconnected from
`lob-live` and `lob-replay`.
Version 0.9.16 completes the isolated compaction crash/failure campaign. It does
not authorize runtime activation or manual/automatic segment deletion; physical
power-loss and guarded reclamation evidence remain mandatory.
Version 0.9.17 adds an internal read-only reclamation plan. Its `Reclaimable`
classification is diagnostic only and must never be used as manual deletion
authorization. The runtime does not invoke the planner.
Version 0.9.18 adds a single-candidate POSIX executor for isolated verification.
It is not an operator command and remains disconnected from every runtime mode;
manual segment deletion remains forbidden.
Version 0.9.19 completes its deterministic logical crash/failure campaign. This
evidence does not replace target-filesystem power-loss qualification, define a
retention policy, or authorize runtime/manual deletion.
Version 0.9.20 defines a disconnected policy API with mandatory segment/byte
limits and optional newest-candidate retention. No production values are
configured and no runtime or operator surface invokes it. Manual deletion
remains forbidden.
Version 0.9.21 adds the non-installed `lob-storage-qualify` build target. Its
`prepare` command writes only a new isolated experiment record and `verify` is
read-only. It has no arm/delete command and must never be pointed at a running
production topology.

For portable startup, `engine.resume_state = false` refuses any existing
journal, primary snapshot, or first backup. With resume enabled, a journal-only
recovery is valid only when retained history begins at global sequence zero. A
snapshot without its journal is incomplete and rejected. See
[`PORTABLE_RUNTIME_PERSISTENCE.md`](PORTABLE_RUNTIME_PERSISTENCE.md) for the
complete startup matrix and migration rule.

For Linux, install the systemd unit from
`packaging/systemd/lob-engine.service`, create the `lob-engine` service user,
and grant it write access to the configured journal/snapshot directory. The
unit deliberately uses `ProtectSystem=strict` and an explicit
`ReadWritePaths` boundary.

Use `lob-live <config.conf>` for the long-running feed service and
`lob-replay <config.conf>` for bounded offline reconstruction. The legacy
`lob-engine <config.conf> [live|replay]` command is retained only for
compatibility.

## Interpretation client process

Start the local supervised consumer with:

```sh
lob-interpretation-client /etc/lob-engine/interpretation-client.example.conf
```

The producer must expose all three configured Unix sockets. The client starts
in a snapshot barrier, acknowledges the authoritative snapshot, and only then
accepts live events. A failed data or control generation is closed completely;
reconnection follows the configured attempt, elapsed-time, and exponential
backoff bounds.

When `output.prometheus_output_path` is set, each metrics generation is written
to a same-directory temporary file and atomically renamed. Point this path at a
node_exporter textfile collector directory or another local collector input.
Failure to publish configured metrics terminates the process with exit code 3.
Reconnect-budget exhaustion returns exit code 2; invalid configuration or CLI
usage returns 64. Lifecycle diagnostics are one-line JSON on stderr.

The final successful textfile publication is also a persistent termination
record. `lob_interpretation_client_runtime_info` identifies the delivery mode
and startup authority outcome; `runtime_terminal`, `runtime_exit_code`, and the
delivery authority generation/epoch series identify the exact fail-closed
result. Route-labeled rotation totals and the last route/status pair distinguish
standalone, within-epoch, and epoch-transition outcomes. These bounded labels
come only from compiled runtime enums, never market data or configuration text.
See [`INTERPRETATION_CLIENT_OPERABILITY.md`](INTERPRETATION_CLIENT_OPERABILITY.md)
for the complete contract and incident triage order.

Set `output.delivery_file_path` to activate the asynchronous, integrity-checked
delivery file. The file is opened exclusively with mode `0600`; corrupt
committed data or a competing writer refuses startup. A torn final record or
uncommitted final transaction may be repaired only when
`delivery_repair_incomplete_tail` is enabled. Output failures terminate the
process with exit code 4.

For long-lived segmented output, `delivery_catalog_base_path` plus
`delivery_catalog_chain_path` explicitly enable chain-backed authority and
chain-aware automatic rotation. This mode is mutually exclusive with the
standalone `delivery_segment_catalog_path`. The optional
`delivery_catalog_chain_legacy_catalog_path` performs an offline one-way
migration; stop every standalone writer before starting the client and do not
restart one after the chain is committed. Startup refuses invalid chain or
catalog evidence instead of promoting backups or recreating authority. See
[`INTERPRETATION_CLIENT_CHAINED_DELIVERY.md`](INTERPRETATION_CLIENT_CHAINED_DELIVERY.md).

`delivery_maximum_transaction_records` must cover the largest snapshot or
replay including two boundary records. `delivery_queue_capacity` is only the
bounded streaming window and may be much smaller. `delivery_producer_wait_ms`
bounds pressure stalls; a timeout rejects the generation and publishes an
ordered rollback. Monitor queue depth, producer waits/timeouts, output failure,
rejection, and persisted-record metrics before enabling a full-market feed.
