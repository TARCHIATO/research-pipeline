# Delivery roadmap

## Delivery policy

Work proceeds one phase at a time. Each phase starts with analysis and a proposed
design, requires user approval before implementation, and ends with files
changed, tests, remaining risks, and a go/no-go decision.

No Git commands are executed by the implementation agent. Coherent validated
source copies are created outside the repository at least once per phase and
approximately every 300-400 changed lines, without `.git`, build trees, caches,
or runtime artifacts.

## Phase 0: product and architecture contract

Status: complete when this document set is reviewed.

Deliverables are product scope, domain model, invariants, protocol target,
error policy, logical architecture, non-functional requirements, and roadmap.

Exit criteria:

- Nasdaq TotalView-ITCH 5.0 over MoldUDP64 is the pinned first adapter target;
- reconstructor and future matching domains are separated;
- complete internal state and configurable publications are defined;
- validity, recovery, quarantine, persistence, and performance contracts are
  explicit;
- current implementation gaps are not represented as production guarantees.

## Phase 1: modular foundations

Status: complete in `v0.2.6-phase-1-runtime-executables`.

Create typed domain IDs, fixed-point values, normalized events, transition
results, validity states, and component interfaces. Refactor build targets into
reusable libraries and focused executables without changing intended feed
behavior yet. Remove mutable process-global engine state and constructor-driven
thread scheduling.

Exit: unit-tested domain contracts compile on macOS and Linux-compatible builds,
and existing behavior is reachable through temporary adapters.

## Phase 2: conformant Nasdaq adapter and simulator

Status: local implementation complete; controlled raw-injection, reference
Linux, and independently sourced Nasdaq evidence remain external closure gates.

Implement exact ITCH 5.0 widths, offsets, message inventory, semantic validation,
MoldUDP64 UDP rerequest framing, validated PCAP input, and complete-packet
simulation. Preserve the legacy synthetic format only under an explicit legacy
test adapter if it remains useful.

Exit: all independent golden messages, malformed cases, multi-message packets,
session lifecycle, and deterministic simulator scenarios pass. Production
compatibility remains provisional until independent real/certification data is
available.

## Phase 3: reconstruction-core correctness

Status: local implementation complete in `v0.4.6-phase-3-match-registry`;
production Linux performance certification and complete Phase 5 persistence
remain separate release gates.

Replace direct order-ID indexing with a bounded opaque-ID index. Enforce order,
instrument, quantity, replacement, price/time, and capacity invariants. Preserve
full Nasdaq auxiliary state and add deterministic deep state digests and offline
consistency checks.

Exit: adversarial lifecycle tests cannot silently corrupt state; snapshot-free
replays produce stable order-level and FIFO-equivalent state.

## Phase 4: session recovery and quarantine

Status: in progress. `v0.5.0-phase-4-session-sequence-foundation` introduces
explicit bounded per-session sequence state and complete-range recovery staging;
`v0.5.1-phase-4-bounded-message-buffer` adds fixed-capacity storage for the
next live-buffering integration lot. `v0.5.2-phase-4-live-recovery-buffering`
connects that storage to recovering sessions and controlled retry/drain.
`v0.5.3-phase-4-buffered-provenance` preserves each buffered live message's
capture timestamp through reordering, compaction, and deferred decoding.
`v0.5.4-phase-4-retry-scheduler-foundation` adds preallocated per-session retry
state, bounded exponential delays, and sticky attempt/time-budget exhaustion.
`v0.5.5-phase-4-runtime-retry-integration` connects that policy to optional
live buffering, readiness, metrics, and the single-owner multicast loop.
`v0.5.6-phase-4-control-sequence-foundation` defines tracker-level heartbeat
and deferred End-of-Session transitions. `v0.5.7-phase-4-control-sequence-integration`
connects those transitions to packet ingestion, recovery scheduling, validity,
and publication suppression. `v0.5.8-phase-4-session-replacement-guard` blocks
same-channel identity changes before sequence tracking and live mutation.
`v0.5.9-phase-4-channel-rebuild-coordinator` validates bounded shadow-rebuild
evidence and issues the owner-thread commit ticket.
`v0.6.0-phase-4-rebindable-pipeline-adoption` consumes that ticket to validate
and adopt an externally owned engine/directory pair, rebind both adapters, and
resume the replacement session at the verified next sequence.
`v0.6.1-phase-4-complete-feed-shadow-owner` owns isolated reconstruction state,
feeds complete MoldUDP64 packets through the production decoder, verifies the
result, and retains adopted generations for safe repeated replacement.
`v0.6.2-phase-4-trusted-source-runner` defines the bounded pull-source contract,
drives the complete rebuild transaction, exports stable metrics, and routes
runtime checkpoints to the active engine while preserving a fail-closed live
barrier around the incomplete snapshot schema.

Implement per-session state machines, bounded live buffering, MoldUDP64 UDP and
Soup recovery providers, complete-range staging, retries, quarantine, and full
rebuild orchestration. Ensure one session cannot contaminate another.

Exit: gap, duplicate, reordering, partial response, timeout, session reset, and
multi-session fault tests prove validity transitions and publication suppression.

## Phase 5: crash-safe persistence

Introduce versioned journal framing, commit boundaries, checksums, persisted
logical length, segment manifest, rotation continuity, flush modes, strong
artifact digests, and FIFO-preserving snapshots. Add schema readers/migrations
for explicitly supported versions.

Progress: `v0.7.0-phase-5-complete-state-primitives` establishes the validated
in-memory boundary required by snapshot v3. It exports price scale, round lot,
all instrument and market auxiliary state, MPID positions, matches, final
validity, and the stock-locate mapping. Order export now follows price/FIFO book
traversal rather than hash-table placement. The existing snapshot format 2 is
intentionally unchanged and remains unsuitable for live replacement.

`v0.7.1-phase-5-portable-binary-codec` adds the host-independent primitive
encoding layer: canonical little-endian integers, exact signed bit patterns,
strict booleans and optionals, bounded text, fixed-point prices, strong IDs, and
complete source contexts. Decoding is fail-closed with sticky first-error
reporting, exact-consumption checks, and exhaustive truncation-prefix tests.
No snapshot version number is consumed by this foundation layer.

`v0.7.2-phase-5-structural-record-codec` adds stable record kinds and bounded
`kind + payload_size + payload` framing for instruments, FIFO orders,
stock-locate mappings, and match-registry entries. One-record decoding supports
concatenated streams without payload copies and rejects unknown kinds,
oversized or truncated frames, trailing payload bytes, and invalid structural
fields. Snapshot v3 is still not exposed to readers or runtime startup.

`v0.7.3-phase-5-state-event-records` completes the record vocabulary for all
authoritative stamped state: instrument directory and trading status,
instrument/market regulatory state, imbalance and reference prices, MPID
positions, circuit-breaker thresholds, IPO quoting, auction collars,
operational halts, and direct-listing discovery. Every record retains its full
source context. Live order/trade mutation events are rejected because their
resulting state is already represented structurally. Snapshot v3 remains
unavailable until its envelope and transactional restore are complete.

`v0.7.4-phase-5-complete-snapshot-v3` adds the complete portable envelope and
library-level checkpoint transaction. The canonical record stream is bound to
its fixed metadata by an artifact SHA-256, while the independently stored state
digest verifies the reconstructed logical engine. Publication writes and syncs
a temporary file, rotates retained backups, atomically renames it, and syncs
the parent directory. Restore is bounded and fail-closed: it validates the
entire artifact, reconstructs fresh engine and directory ownership, enforces
their bijection and source identity, and returns state only after consistency
and digest verification. Format 2 remains isolated and is never upgraded
implicitly. Runtime startup and the existing incomplete journal do not consume
v3 yet; that migration is the next persistence boundary.

`v0.7.5-phase-5-journal-event-codec` defines the complete portable event schema
needed by the replacement journal. It covers all 21 normalized event kinds,
including session controls, the complete order lifecycle, trades, corrections,
all retained state events, and bounded adapter diagnostics. Every record carries
its complete source context. The 11 state-event encodings are delegated to the
snapshot codec and compile-time mapping checks prevent schema drift. Canonical
round trips, every-prefix truncation, trailing bytes, unknown kinds, and invalid
domains are tested. This is an unframed payload codec: `LOBEVT1`, runtime replay,
durable batch commits, and torn-tail recovery remain unchanged until the next
lot.

`v0.7.6-phase-5-journal-batch-codec` wraps complete normalized events in a
bounded portable batch format. Its fixed header binds total and payload lengths,
an exact contiguous journal-sequence range, event count, and source identity.
Each event is independently length-prefixed. SHA-256 covers the header and full
payload, while a repeated total length and terminal commit magic close the
frame. Decoding supports concatenated batches, enforces exact inner consumption,
and distinguishes every incomplete prefix from committed corruption. This lot
does not write files: the next writer must persist and sync the pre-commit bytes,
publish the terminal marker last, sync again, and recover only a verified
contiguous prefix.

`v0.7.7-phase-5-journal-file-commit-recovery` implements the POSIX file boundary
for format 2. A non-blocking exclusive file lock enforces one cooperating writer;
only regular close-on-exec files are accepted. Append writes the batch body,
synchronizes it, writes the terminal commit marker last, and synchronizes again.
New file creation also syncs the parent directory. The streaming scanner reads
one bounded frame at a time, validates every digest and inner event, and enforces
cross-batch global sequence and source continuity. Reopen may truncate and sync
only an `IncompleteTail`; committed corruption, unsupported formats, limits,
I/O failures, and visitor rejection fail closed. Every byte prefix of a second
batch is tested as a recoverable tail. The runtime, segment rotation, and
snapshot-v3 restart transaction remain unmodified.

`v0.7.8-phase-5-transactional-restart` composes complete snapshot v3 and journal
format 2 into one fail-closed library restart transaction. A non-blocking shared
journal lease excludes a cooperating writer for the complete operation. The
journal is fully validated before any replay, then scanned again while events
strictly after the snapshot cut-over are applied to fresh engine and stock
directory ownership. Source identity, global journal continuity, closed-state
semantics, normalized transition results, an unchanged second scan, logical
state digest, deep engine consistency, and the exact locate-to-instrument
bijection are all mandatory. No partial state is returned on failure. Runtime
ingestion and startup remain on the isolated legacy formats until a dedicated
normalized-event persistence tap can establish the same durability boundary.

`v0.7.9-phase-5-normalized-event-commit` establishes that write-side boundary
without activating it in the legacy runtime. Commit-aware engine apply stages
official book publications, mutates through the authoritative normalized apply,
commits only accepted events, and releases publication only after success.
Commit failure discards publication and quarantines the non-rollbackable
in-memory mutation. A concrete journal committer enforces exact format-2 global
sequence resumption and sticky source/write/sync failure. `IngestionPipeline`
can opt into the boundary through explicit non-owning configuration and exports
commit/failure counters and stable Prometheus metrics. One event is committed
per batch in this first correctness-oriented policy; runtime ownership, startup
adoption, group commit, rotation, and crash evidence remain open.

`v0.8.0-phase-5-portable-runtime-persistence` activates the complete backend
behind explicit configuration. Startup fails closed over fresh, journal-only,
snapshot-plus-journal, and first-backup recovery policies; journal-only recovery
requires retained global sequence zero. The runtime owns exact committer
resumption, disables the legacy archive sink in portable mode, terminates on
commit failure, and checkpoints the active engine plus stock directory at the
last committed normalized-event sequence. Legacy persistence remains isolated
and no conversion or dual writing is attempted. Runtime process evidence covers
fresh replay, shutdown checkpoint, restart, sequence continuation, and state
continuation. Journal-v2 rotation, a binding manifest, group commit, and
forced-crash certification remain open at that version boundary.

`v0.8.1-phase-5-process-crash-evidence` adds an explicit default-null boundary
observer that cannot be activated through runtime configuration. Forked POSIX
children terminate inside the real writers after each of four journal append
boundaries and eight snapshot publication boundaries. Parent-side restart proves
commit-marker authority, incomplete-tail repair, old/new snapshot generation
selection, exact state and sequence recovery, and safe stale-temporary cleanup.
The previous primary backup is now synchronized before publication. This closes
deterministic process-crash evidence for the current unsegmented backend;
injected I/O failures, physical power loss, rotation, a binding manifest, and
cross-host replay remain open at that version boundary.

`v0.8.2-phase-5-persistence-io-failure-evidence` extends the same default-null
observer with named pre-operation failure decisions. Four journal and ten
snapshot write/sync/copy/rename/close cases prove sticky writer failure,
commit-marker authority after uncertain final sync, incomplete-tail repair,
old/new primary selection, and successful subsequent checkpoint publication.
Runtime configuration still cannot activate the seam. Real short writes,
filesystem/device faults, power loss, rotation, a binding manifest, and
cross-host replay remain open at that version boundary.

`v0.8.3-phase-5-persistence-manifest-foundation` defines the fixed 160-byte
manifest codec, self-digest, strict field validation, and synced retained-file
publisher. Exhaustive corruption, truncation, invalid-field, round-trip, and
retention tests close the isolated format boundary.

`v0.8.4-phase-5-persistence-manifest-integration` publishes that authority after
each portable snapshot. It binds the snapshot artifact SHA-256, exact committed
journal-prefix SHA-256 and batch boundary, authorized next global sequence, and
complete feed/channel/session/trading-day identity. Restart validates the
binding under the shared journal lease, permits a contiguous journal extension,
and searches retained snapshot/manifest generations by cryptographic identity
rather than suffix. Pre-manifest snapshots are ignored only when a complete
journal from sequence zero permits safe migration. Manifest crash/I/O campaigns,
journal segmentation and rotation, physical power loss, and cross-host replay
remain open.

`v0.8.5-phase-5-manifest-failure-evidence` extends the default-null observer to
eight manifest publication boundaries and ten named operations. Forked exits
and returned failures prove old-manifest/retained-snapshot authority before the
publication rename and new-manifest/primary-snapshot authority after it through
the complete portable restart path. Every case then publishes a normal
checkpoint. Real storage faults, physical power loss, journal segmentation and
rotation, and cross-host replay remain open.

`v0.8.6-phase-5-journal-segment-catalog-foundation` defines the portable
journal-segment descriptor model and canonical catalog format 1. The strict
codec binds segment order, state, committed extent, event and global-sequence
ranges, source identity, content digest, and predecessor digest behind a
catalog-wide SHA-256 digest. Runtime rotation remains disabled.

`v0.8.7-phase-5-journal-segment-catalog-evidence` adds exhaustive truncation
and single-byte corruption campaigns plus negative evidence for continuity,
retained-prefix anchoring, active-segment placement, empty-segment semantics,
source identity, event ranges, and resource limits. Crash-safe catalog
publication and runtime consumption remain open.

`v0.8.8-phase-5-journal-segment-catalog-publication` adds bounded file restore
and a retained publisher with synchronized temporary and backup files, atomic
primary replacement, parent-directory synchronization, and deterministic
publication boundaries. Runtime consumption and failure campaigns remain open.

`v0.8.9-phase-5-journal-segment-catalog-failure-evidence` exercises all eight
abrupt-exit boundaries and ten returned-operation failures. Every case proves
old-primary authority before rename or new-primary visibility after rename,
then completes a clean recovery publication. Runtime consumption remains open.

`v0.9.0-phase-5-segmented-manifest-format` adds backward-compatible manifest
format 2 with catalog generation, checkpoint-segment ID, and catalog artifact
digest. Format 1 remains byte-identical, while the single-journal restart path
rejects format 2 until semantic catalog validation is integrated.

`v0.9.1-phase-5-segment-catalog-authority` computes complete catalog artifact
identity, validates the checkpoint descriptor against manifest format 2, and
selects an exact authorized catalog from a bounded primary/retained candidate
set. The single-journal restart path remains closed to segmented manifests.

`v0.9.2-phase-5-segmented-journal-scanner` adds canonical segment paths and a
read-only metadata scanner for sealed descriptors, active-prefix extension,
cross-segment continuity, and aggregate resource limits.

`v0.9.3-phase-5-segmented-journal-replay` visits batches in catalog order after
complete validation, compares every replay scan, and requires a final unchanged
topology. Visitor refusal, mutation, torn tail, missing file, and continuity or
limit failure remain fail-closed. Stable lease ownership remains open.

`v0.9.4-phase-5-journal-read-lease` adds the move-only shared-lock primitive
for scanning one stable descriptor. It proves cooperative writer exclusion,
device/inode identity across hard links, stable reads after path replacement,
and explicit ownership transfer. Multi-file acquisition remains the next gate.

`v0.9.5-phase-5-segmented-lease-set` acquires every canonical segment before
validation and holds the complete ordered set through replay and final checks.
Unavailable leases and duplicate inodes fail closed; cooperative writer
exclusion and detection of tested lock-ignoring appends are explicit evidence.

`v0.9.6-phase-5-segmented-transactional-restart` restores a manifest-bound
snapshot into private state, skips catalog history through the checkpoint, and
applies the contiguous segment extension under the verified lease set. State is
returned only after replay, engine, directory, and digest validation.

`v0.9.7-phase-5-segmented-restart-authority` joins bounded ordered manifest,
snapshot, and catalog candidates by exact cryptographic authority. Fixed-memory
snapshot inspection avoids speculative LOB construction, and full restart
attempts remain bounded by manifest count.

`v0.9.8-phase-5-segmented-runtime-handoff` holds one topology guard across
authority selection, private replay, read-lease release, and exclusive active-
writer acquisition. It rechecks sequence continuity and retains the guard for
the complete writer lifetime.

`v0.9.9-phase-5-segmented-event-committer` owns that handoff with the restored
engine and directory, assigns every accepted event the exact next global
sequence, and preserves durable commit before official publication. Append
failure is sticky and drives engine quarantine without sequence advancement.

`v0.9.10-phase-5-segmented-rotation-preparation` closes and scans the active
writer into an exact sealed descriptor, creates and directory-syncs an empty
successor, and retains guard/writer ownership while commits are blocked. The old
catalog remains authoritative, making interruption retryable without exposing
the successor.

`v0.9.11-phase-5-segmented-authority-publication` retains and publishes the new
snapshot and prepared catalog before switching authority with the manifest. It
fully reconstructs that authority under the guard, reopens the successor only
after exact state verification, and makes uncertain failures sticky.

`v0.9.12-phase-5-segmented-rotation-failure-campaign` exercises 24 abrupt-exit
boundaries and 30 returned-operation failures across the complete snapshot,
catalog, and manifest transaction. Every case proves exact old/new authority
selection and complete state reconstruction before cleanup.

`v0.9.13-phase-5-segmented-artifact-cleanup` classifies and durably removes
publisher temporary files plus only the canonical empty orphan successor while
the committer retains topology ownership. Symlinks, non-regular files, path
aliases, non-empty successors, and competing locks are refused per artifact;
partial cleanup does not invalidate the selected authority or active writer.

`v0.9.14-phase-5-segmented-retention-pruning` fully reconstructs the selected
primary authority before pruning backup suffixes above a configured bound. It
does not assume suffix alignment: exact snapshot/catalog dependencies of kept
manifests remain protected across suffixes, while excess manifests and
redundant data are removed under topology ownership.

`v0.9.15-phase-5-segmented-catalog-compaction` publishes a new catalog rooted
at the sealed snapshot checkpoint plus its active successor, then switches
authority with a binding manifest last. The compact authority and previous
complete retained authority both restart; physical segment deletion remains
forbidden.

`v0.9.16-phase-5-segmented-compaction-failure-campaign` proves process crashes
at all 16 composed catalog/manifest boundaries and returned failures at all 20
injectable operations. Restart selects the retained full catalog before the
manifest switch and the compact catalog afterward, while all segment files
remain physically present.

`v0.9.17-phase-5-segmented-reclamation-plan` adds a topology-guarded read-only
inventory of all primary/retained manifest and catalog artifacts plus canonical
segment files. It classifies selected, retained, conservative, and unreferenced
dependencies but deliberately provides no deletion authority.

`v0.9.18-phase-5-segmented-reclamation-executor` removes at most the oldest
unreferenced segment on POSIX after two consistent guarded plans and a complete
primary restart proof. It validates and locks the exact inode, synchronizes the
parent directory, proves restart again, and continuity-checks the active writer.

`v0.9.19-phase-5-segmented-reclamation-failure-campaign` proves every logical
executor transition with seven process-exit boundaries and seven returned
failures. Fresh startup always reconstructs the primary authority; failures
after unlink are quarantined while a refused unlink leaves the committer ready.

`v0.9.20-phase-5-bounded-segmented-reclamation` composes independently proven
single-candidate transactions under explicit per-run segment and byte ceilings.
It retains a configurable newest-candidate safety tail, replans before every
deletion, reports partial progress, and stops at the first failure.

`v0.9.21-phase-5-storage-qualification-record` adds a durable, checksum-bound
experiment record and read-only post-reboot verifier. It rejects same-boot
replay and validates authority plus boundary-specific candidate outcomes. The
repository deliberately exposes no destructive hardware-arming command.

Exit: process-crash tests at every write boundary restore the scanner-authorized
state or refuse startup explicitly; returned-operation and real storage failures
are distinguished; exported artifacts replay on another host.

## Phase 6: publication, observability, and control

Define the versioned binary event/snapshot/replay protocol, publication filters,
consumer recovery, stable Prometheus metrics, asynchronous JSON alerts, readiness
semantics, and private control API. Resolve publication ownership and shutdown
races.

Progress: `v0.10.25-phase-6-operable-interpretation-client` extends the first
additive local boundary for an external mathematical interpreter. The prior
`v0.10.3-phase-6-pre-ipc-hardening` lot provides a
dedicated bounded SPSC ring, value-only normalized events with complete source
identity and integer-tick fields, fail-closed overflow state, source-health
notifications, and an owner-thread snapshot writer API. The gate is disabled by
default and does not alter `BookEvent`, legacy persistence, or the existing
publisher ring. Authenticated control, consumer replay, and production
multi-client
lifecycle remain open. The new codec defines that first inter-process byte
boundary without activating a transport: event metadata, quality/control
records, and snapshot records use explicit little-endian fields, a versioned
16-byte frame header, bounded lengths, and strict fail-closed decoding.
Normalized event payloads reuse the canonical journal event codec, so the
in-process C++ layout cannot become an accidental client ABI. The consumer
state machine now validates complete snapshot boundaries, source identity,
kinetic sequence continuity, bounded snapshot cardinality, duplicates, and
sticky resynchronization independently of any transport.
The Unix-domain publisher/client now adds partial-read stream assembly, a
private 0600 endpoint, one-client non-blocking delivery, bounded output
backpressure, and fail-closed disconnect semantics without coupling the
authoritative engine to a socket.
The gate-to-transport bridge now owns the explicit pump between the SPSC export
gate and the Unix publisher: a newly accepted client is held behind a complete
snapshot, the `SnapshotReady` marker is preserved on the wire to maintain
kinetic continuity, and stale pre-session records are discarded and counted.
Runtime configuration now exposes the Unix stream as an opt-in transport for
`lob-live` and `lob-replay`; the runtime services it from its control/replay
loops, enforces snapshot publication, and exports transport health metrics.
The new control contract adds bounded versioned request/response frames for
ping, explicit resynchronization requests, and client acknowledgements. It
reports request identity, server sequence, acknowledgement sequence, and a
sticky resynchronization indication. The local control endpoint now exposes
that contract on a separate 0600 Unix socket with one owner, one client,
bounded input/output, request/response correlation, timeout-bounded client
calls, and fail-closed malformed-request handling. Runtime activation remains
explicit and requires the Unix data stream plus snapshots. The control
endpoint now exports stable Prometheus counters and connection state for
requests, responses, client lifecycle, malformed input, handler failures, and
response backpressure. Metric publication is a relaxed atomic snapshot and
does not add work to the market-data hot path.
The replay foundation adds opt-in owner-thread retention of canonical event
frames with independent event and byte ceilings. It evicts only the oldest
complete frames, rejects non-contiguous appends, resets at an authoritative
snapshot boundary, and refuses ranges outside the retained window instead of
returning partial history. The private replay endpoint now reports typed
unavailability reasons so clients can select snapshot fallback deterministically.

Exit: independent clients can detect gaps, obtain snapshot/replay, and verify
state; monitoring and control cannot block or mutate the hot path unexpectedly.

## Phase 7: production hardening and optimization

Add fuzzing, sanitizers, TSan, network fault injection, resource exhaustion,
soak, packaging, operations drills, and reproducible performance certification.
Optimize only measured bottlenecks while maintaining portable logic and a
separate Linux x86-64 native build.

Exit: all quality gates pass and documented latency, jitter, throughput, memory,
RPO, and RTO targets are met on the reference platform.

## Phase 8: high availability

Run independent active and standby reconstructors, compare source positions and
state digests, implement leader lease and fencing, and test failover without
dual official publishers. Keep journals local to each engine.

Exit: automated process, host, network, and controlled site-failure exercises
meet published recovery guarantees without ambiguous leadership.

## Phase 9: future matching product

Specify client commands, risk boundary, matching rules, acknowledgements,
executions, simulation clock, and command journal as a separate domain. Reuse
only primitives proven appropriate by benchmarks and invariants.

Exit: a separate roadmap and product contract are approved. Matching work never
weakens reconstructor correctness or protocol compatibility.

## Current implementation assessment

Phases 1 through 3 are locally complete. Phase 4 has bounded per-session
sequencing, live recovery buffering, retry exhaustion, control-message
integration, replacement quarantine, complete-feed shadow ownership, and
owner-thread adoption. Its remaining product work is a concrete trusted
complete-feed transport and automatic live-runtime rebuild trigger.

Phase 5 now provides portable snapshot, journal, manifest, segmented restart,
rotation, reclamation, crash and returned-I/O campaigns, plus a non-destructive
power-loss qualification record. These satisfy the local deterministic beta
boundary. Group-commit tuning, cross-host evidence, and real device/reboot or
power-loss experiments remain production-certification work.

Phase 6 has a versioned event/snapshot/replay protocol, local data/control/
replay transports, consumer recovery, bounded durable output, chain-backed
client startup and rotation, runtime-level chained failure campaigns, and
terminal operability evidence. Version 0.10.81 passes the accumulated
Release/ASan/UBSan/replay/install/package gate and is the deterministic usable
beta for the defined single-machine scope. Production Linux certification,
independently sourced Nasdaq evidence, controlled raw Layer-2 validation, high
availability, and the matching product remain outside the beta milestone.

## Version map

- `v0.0.0-baseline`: unmodified audited starting point.
- `v0.1.0-phase-0-product-contract`: scope, domain model, invariants.
- `v0.1.1-phase-0-protocol-policy`: protocol target and error policy.
- `v0.1.2-phase-0-architecture`: architecture, requirements, roadmap, and status
  alignment.
- `v0.2.0-phase-1-domain-types`: strong domain IDs, fixed-point values, source
  identity, and validity types.
- `v0.2.1-phase-1-events-results`: normalized event vocabulary and typed
  transition/decode outcomes.
- `v0.2.2-phase-1-explicit-ownership`: removal of mutable global engine,
  directory, publication, and scheduling ownership.
- `v0.2.3-phase-1-normalized-apply`: authoritative normalized-event apply
  boundary and explicit quarantine semantics.
- `v0.2.4-phase-1-normalized-bridge`: legacy wire adapter isolated behind the
  normalized ingestion pipeline.
- `v0.2.5-phase-1-build-libraries`: reusable engine/runtime CMake targets and
  intentional profiling variants.
- `v0.2.6-phase-1-runtime-executables`: shared runtime with explicit `lob-live`
  and `lob-replay` roles plus the compatibility launcher.
- `v0.3.0-phase-2-spec-wire-foundation`: pinned specification identities,
  exact 23-message inventory, and bounded big-endian wire readers.
- `v0.3.1-phase-2-normalized-vocabulary`: lossless normalized vocabulary and
  source provenance for the complete pinned Nasdaq message inventory.
- `v0.3.2-phase-2-system-directory`: bounds-safe Nasdaq common-header decoder,
  complete system lifecycle (`S`), and full stock directory (`R`).
- `v0.3.3-phase-2-market-administration`: trading action, Reg SHO, participant
  position, and market-wide circuit-breaker messages (`H`, `Y`, `L`, `V`, `W`).
- `v0.3.4-phase-2-auction-status`: IPO quoting, LULD collars, operational halts,
  and direct-listing price discovery (`K`, `J`, `h`, `O`).
- `v0.3.5-phase-2-orders`: lossless 64-bit order lifecycle decoding and semantic
  validation for add, attributed add, execute, priced execute, cancel, delete,
  and replace (`A`, `F`, `E`, `C`, `X`, `D`, `U`). The decoder is conformant;
  applying arbitrary Nasdaq order references remains deliberately blocked by
  the direct-index runtime limitation scheduled for Phase 3.
- `v0.3.6-phase-2-complete-itch`: complete 23-message decoder coverage with
  non-cross trades, cross trades, broken trades, NOII, and retail interest
  (`P`, `Q`, `B`, `I`, `N`), including revision-specific value domains.
- `v0.3.7-phase-2-moldudp64`: atomic, bounds-safe MoldUDP64 downstream framing,
  exact control-packet semantics, sequence-overflow checks, zero-length message
  support, strict trailing-byte rejection, and standard UDP rerequest encoding.
- `v0.3.8-phase-2-pcap`: strict classic-PCAP global and record validation,
  both byte orders, microsecond and nanosecond captures normalized to epoch
  nanoseconds, Ethernet link-type enforcement, and explicit truncation errors.
- `v0.3.9-phase-2-network-frames`: classified and bounds-safe Ethernet,
  double-VLAN, IPv4/options, IPv6/extensions, and UDP validation with explicit
  fragmentation policy, exact nested lengths, and retained endpoint metadata.
- `v0.3.10-phase-2-validated-ingestion`: runtime-selectable Nasdaq or isolated
  legacy adapter, configured IPv4/UDP endpoint filtering, optional IPv4/UDP
  checksum enforcement, and bounded quarantine instead of direct-index growth
  for opaque Nasdaq order references outside the Phase 2 runtime capacity.
- `v0.3.11-phase-2-packet-encoder`: bounded deterministic MoldUDP64 downstream
  and Ethernet/VLAN/IPv4/UDP encoding with mandatory valid network checksums and
  production-parser round-trip tests.
- `v0.3.12-phase-2-itch-encoder-foundation`: typed, validated encoders for the
  ITCH common header, system lifecycle, stock directory, trading action, and
  Reg SHO messages with production-adapter round-trip tests.
- `v0.3.13-phase-2-itch-auction-status`: typed, validated encoders for IPO
  quoting, LULD collars, operational halts, and direct-listing price discovery,
  including revision-specific value and timestamp domains.
- `v0.3.14-phase-2-itch-orders`: typed, validated encoders for the complete
  displayed-order lifecycle (`A`, `F`, `E`, `C`, `X`, `D`, `U`) preserving
  opaque 64-bit references, match numbers, attribution, and Price(4) values.
- `v0.3.15-phase-2-complete-itch-encoder`: typed encoder coverage for all 23
  pinned ITCH message types, completed by trades, crosses, broken trades, NOII,
  and retail interest (`P`, `Q`, `B`, `I`, `N`).
- `v0.3.16-phase-2-scenario-dsl-foundation`: strict deterministic scenario
  grammar, line diagnostics, packet grouping, quoted values, and representative
  typed `S/R/A/D` commands without raw-wire bypasses.
- `v0.3.17-phase-2-scenario-dsl-admin`: typed DSL commands for administration,
  market-wide status, IPO, collars, operational halts, and direct listing
  (`H`, `Y`, `L`, `V`, `W`, `K`, `J`, `h`, `O`).
- `v0.3.18-phase-2-complete-scenario-dsl`: all 23 pinned ITCH message types are
  reachable through strict typed DSL commands, completed by attributed orders,
  executions, cancels, replacements, trades, crosses, breaks, NOII, and retail
  interest (`F`, `E`, `C`, `X`, `U`, `P`, `Q`, `B`, `I`, `N`); every Stock
  Directory field is explicit rather than inherited from simulator defaults.
- `v0.3.19-phase-2-simulator-pcap`: focused `lob-sim` executable and a fully
  deterministic DSL-to-ITCH-to-MoldUDP64-to-Ethernet/IPv4/UDP classic-PCAP
  path with nanosecond timestamps, valid checksums, and production-reader
  round-trip validation.
- `v0.3.20-phase-2-simulator-network-output`: logically isolated, paced
  MoldUDP64 UDP transmission and privileged full-frame Layer 2 injection using
  Linux AF_PACKET or macOS BPF, with explicit interface, privilege, and platform
  errors and no silent transport fallback.
- `v0.3.21-phase-2-simulator-faults`: typed MoldUDP64 heartbeat and end-of-session
  controls, strict empty-packet rejection, and ordered post-encode MoldUDP64 or
  Ethernet mutations for truncation, invalid fields, unknown message types,
  duplicate, gap, and out-of-order campaigns.
- `v0.3.22-phase-2-end-to-end-evidence`: full public-boundary DSL-to-PCAP-to-
  ingestion tests for nominal lifecycle, controls, sequence faults, malformed
  protocol layers, and unknown-type quarantine; the evidence report separates
  verified behavior from Phase 3/4 debt and remaining external certification.
- `v0.3.23-phase-2-multi-session-simulation`: session-switch directives attach
  an exact MoldUDP64 identity to every simulated packet, with interleaved
  end-to-end capture evidence for independent sequence spaces.
- `v0.3.24-phase-2-load-expansion`: bounded repeat directives advance MoldUDP64
  data sequence numbers by exact message counts and attach zero-delay burst or
  explicit nanosecond sustained pacing to each expanded packet.
- `v0.4.0-phase-3-opaque-order-index-foundation`: preallocated open-addressing
  lookup for opaque 64-bit order references, bounded by active-order count
  instead of numeric ID magnitude, with collision, deletion, saturation, and
  Nasdaq ingestion evidence.
- `v0.4.1-phase-3-lifecycle-consistency`: defensive legacy mutation semantics
  and bounded deep consistency inspection across the opaque-ID index, sorted
  price ladders, intrusive FIFO links, and snapshot write/restore boundaries.
- `v0.4.2-phase-3-deterministic-state-digest`: canonical, schema-versioned
  SHA-256 of logical engine state, including instrument and tape metadata plus
  exact price/FIFO order, with repeated normalized-replay equivalence evidence.
- `v0.4.3-phase-3-auxiliary-state`: source-stamped latest-value retention for
  complete directory metadata, trading reasons, regulatory state, MWCB levels,
  NOII, reference prices, IPO quoting, auction collars, operational halts, and
  direct-listing price discovery, all included in digest schema 2.
- `v0.4.4-phase-3-order-attribution`: fixed-width displayed-order attribution
  retained in the 48-byte hot order object, inherited across replacement,
  included in digest schema 3, and preserved by explicit snapshot format 2.
- `v0.4.5-phase-3-participant-positions`: configurable preallocated index of
  `(instrument, MPID)` positions with in-place updates, explicit saturation,
  retained source provenance, and canonical digest schema 4 ordering.
- `v0.4.6-phase-3-match-registry`: configurable bounded match retention for
  displayed executions, non-cross trades, crosses, printability, and Broken
  Trade correction without recreating displayed liquidity; digest schema 5.
- `v0.5.0-phase-4-session-sequence-foundation`: explicit bounded per-session
  sequence states, complete-range recovery staging before delivery, strict
  recovery validation, sticky best-effort compromise, and capacity isolation.
- `v0.5.1-phase-4-bounded-message-buffer`: preallocated descriptor and byte
  arenas for out-of-order messages, contradictory-duplicate detection,
  contiguous acknowledged drain, explicit saturation, and capacity reuse.
- `v0.5.2-phase-4-live-recovery-buffering`: optional authoritative ingestion
  path that buffers complete live messages while recovery is pending, drains
  them in sequence after controlled retry, verifies engine consistency before
  validity promotion, and suppresses publication outside `Valid` state.
- `v0.5.3-phase-4-buffered-provenance`: optional capture metadata retained in
  the bounded descriptor arena and restored into `SourceContext` only while its
  buffered live message is decoded, with compaction and end-to-end PCAP
  evidence.
- `v0.5.4-phase-4-retry-scheduler-foundation`: deterministic preallocated
  control-plane retry slots with idempotent scheduling, saturating exponential
  backoff, independent attempt and elapsed-time budgets, and terminal exhaustion
  that cannot be reset by a later packet.
- `v0.5.5-phase-4-runtime-retry-integration`: validated opt-in live buffering
  and retry configuration, owner-thread scheduled retries, recovery-aware
  readiness, stable aggregate Prometheus metrics, and terminal shutdown on
  scheduler or retry failure.
- `v0.5.6-phase-4-control-sequence-foundation`: tracker-level heartbeat and
  End-of-Session next-sequence semantics, stale-control protection, bounded
  forward recovery, target extension, and close only after continuity is
  restored.
- `v0.5.7-phase-4-control-sequence-integration`: parsed transport controls
  routed through per-session sequence state and runtime retry scheduling, with
  recovery validity asserted before synchronous provider delivery and restored
  only after the global consistency gate.
- `v0.5.8-phase-4-session-replacement-guard`: fixed-storage channel identity,
  sticky replacement detection before tracker allocation, explicit rebuild-only
  authorization seam, quarantine counters, and immediate live shutdown.
- `v0.5.9-phase-4-channel-rebuild-coordinator`: fixed-session rebuild
  transaction with contiguous position accounting, message/deadline limits,
  authority and consistency evidence, deterministic digest, and retryable
  owner-thread swap rejection without premature session authorization.
- `v0.6.0-phase-4-rebindable-pipeline-adoption`: verified engine/directory
  adoption, adapter rebinding, exact sequence reset, and monotonic tracker
  history across the channel replacement boundary.
- `v0.6.1-phase-4-complete-feed-shadow-owner`: isolated complete-packet rebuild,
  strict source continuity and decode evidence, verified adoption, and safe
  retirement of previously owned generations after repeated swaps.
- `v0.6.2-phase-4-trusted-source-runner`: pull-based source/cursor contract,
  bounded orchestration, rebuild metrics, active-engine snapshot routing, and
  explicit runtime refusal while complete checkpoints are unavailable.
- `v0.7.0-phase-5-complete-state-primitives`: validated complete-state
  export/restore, exact directory mapping restoration, FIFO-preserving order
  traversal, final-validity restoration, and digest-equivalent adversarial
  round-trip evidence.
- `v0.7.1-phase-5-portable-binary-codec`: canonical padding-free persistence
  primitives with checked domain decoding, sticky errors, exact consumption,
  endian evidence, and every-prefix truncation rejection.
- `v0.7.2-phase-5-structural-record-codec`: bounded self-framed instrument,
  FIFO order, stock-directory, and match records with canonical re-encoding,
  stream walking, strict structural validation, and corruption evidence.
- `v0.7.3-phase-5-state-event-records`: portable records for every retained
  instrument, market, auction, regulatory, and MPID event with exact source
  provenance, canonical round trips, and explicit live-mutation rejection.
- `v0.7.4-phase-5-complete-snapshot-v3`: canonical complete-state snapshot
  envelope, metadata/payload and logical-state digests, synced atomic
  publication with retained backups, and bounded transactional owned restore.
- `v0.7.5-phase-5-journal-event-codec`: canonical portable encoding for all 21
  normalized events with exact source context, shared snapshot-state payloads,
  strict domain validation, and exhaustive truncation rejection.
- `v0.7.6-phase-5-journal-batch-codec`: bounded version-2 batch framing with
  sequence/source metadata, length-framed events, header/payload SHA-256,
  terminal commit marker, concatenation, and every-prefix truncation evidence.
- `v0.7.7-phase-5-journal-file-commit-recovery`: exclusive POSIX writer,
  staged dual-sync commit, streaming prefix validation, strict cross-batch
  continuity, and controlled incomplete-tail truncation on reopen.
- `v0.7.8-phase-5-transactional-restart`: shared journal lease, two-pass
  validation/replay into fresh snapshot-v3 ownership, strict source and cut-over
  compatibility, stock-directory reconstruction, and final digest,
  consistency, and bijection gates.
- `v0.7.9-phase-5-normalized-event-commit`: accepted-event commit interface,
  exact journal-v2 sequence resumption, publication deferral until commit,
  persistence-failure quarantine, opt-in ingestion integration, and stable
  commit/failure metrics.
- `v0.8.0-phase-5-portable-runtime-persistence`: explicit portable backend,
  fail-closed startup matrix, journal-only complete-history recovery, exact
  writer continuation, publication-only fan-out, and coherent complete-state
  runtime checkpoints.
- `v0.8.1-phase-5-process-crash-evidence`: opt-in persistence boundary
  observer, forked abrupt-exit campaigns over journal and snapshot publication,
  verified restart authority, stale-temporary cleanup, and synchronized primary
  backup publication.
- `v0.8.2-phase-5-persistence-io-failure-evidence`: deterministic failures for
  journal and snapshot write/sync/copy/rename/close operations, sticky
  fail-closed behavior, exact restart authority, and recovery by a subsequent
  checkpoint.
- `v0.8.3-phase-5-persistence-manifest-foundation`: fixed portable manifest
  codec, self-digest, strict validation, and synced retained-file publication.
- `v0.8.4-phase-5-persistence-manifest-integration`: snapshot/journal-prefix
  digest binding under restart lease, exact boundary and next sequence,
  retained-generation selection, and safe pre-manifest migration policy.
- `v0.8.5-phase-5-manifest-failure-evidence`: eight abrupt-exit boundaries and
  ten returned-operation failures over manifest publication, verified through
  retained or primary restart authority and subsequent checkpoint recovery.
- `v0.8.6-phase-5-journal-segment-catalog-foundation`: portable segment model,
  canonical catalog format 1, strict structural and continuity validation, and
  catalog self-digest without runtime rotation activation.
- `v0.8.7-phase-5-journal-segment-catalog-evidence`: exhaustive truncation,
  corruption, continuity, retained-anchor, empty-active, and resource-limit
  evidence for the isolated catalog boundary.
- `v0.8.8-phase-5-journal-segment-catalog-publication`: bounded file restore,
  synchronized temporary and retained backups, atomic primary replacement,
  directory synchronization, and deterministic verification boundaries.
- `v0.8.9-phase-5-journal-segment-catalog-failure-evidence`: eight abrupt-exit
  boundaries, ten returned-operation failures, exact old/new primary authority,
  and successful subsequent publication recovery.
- `v0.9.0-phase-5-segmented-manifest-format`: byte-compatible format 1 support,
  strict format 2 segmented authority envelope, corruption/truncation evidence,
  and explicit rejection by the current single-journal restart path.
- `v0.9.1-phase-5-segment-catalog-authority`: full catalog artifact identity,
  exact checkpoint-descriptor validation, bounded retained-candidate selection,
  and continued fail-closed runtime isolation.
- `v0.9.2-phase-5-segmented-journal-scanner`: deterministic path layout,
  exact sealed and active-prefix validation, cross-file continuity, aggregate
  limits, and read-only active extension support.
- `v0.9.3-phase-5-segmented-journal-replay`: ordered visitor replay between
  exact topology checks, with explicit rejection of mutation, torn tails,
  visitor refusal, missing files, continuity breaks, and resource exhaustion.
- `v0.9.4-phase-5-journal-read-lease`: shared read ownership and descriptor-
  based scanning with writer exclusion, stable inode identity, hard-link
  comparison, path-replacement stability, and move-only lifetime semantics.
- `v0.9.5-phase-5-segmented-lease-set`: ordered all-file acquisition before
  validation, duplicate-inode rejection, replay through held descriptors,
  cooperative writer exclusion, and lock-ignoring mutation detection.
- `v0.9.6-phase-5-segmented-transactional-restart`: private snapshot restore,
  manifest/catalog authority validation, checkpoint-aware segmented replay,
  transition diagnostics, and atomic state exposure after final consistency.
- `v0.9.7-phase-5-segmented-restart-authority`: bounded retained candidate
  inspection, exact three-artifact joins, manifest-priority fallback, fixed-
  memory snapshot hashing, and selected-path diagnostics.
- `v0.9.8-phase-5-segmented-runtime-handoff`: topology-guarded restore-to-
  writer transfer, exclusive active ownership, empty/extended continuity
  checks, competing-owner rejection, and ordered writer-before-guard release.
- `v0.9.9-phase-5-segmented-event-committer`: non-rotating restored-state and
  writer ownership, exact next-sequence assignment, durability-before-
  publication composition, sticky failure, and quarantine evidence.
- `v0.9.10-phase-5-segmented-rotation-preparation`: exact active sealing,
  durable empty-successor creation, orphan retry/rejection rules, blocked
  pre-authority commits, and old-catalog crash recovery.
- `v0.9.11-phase-5-segmented-authority-publication`: snapshot/catalog-first and
  manifest-last publication, retained old-authority fallback, full post-switch
  reconstruction, and successor commit resumption.
- `v0.9.12-phase-5-segmented-rotation-failure-campaign`: composed 24-boundary
  process-crash and 30-operation failure evidence with deterministic authority
  selection and no mixed-generation exposure.
- `v0.9.13-phase-5-segmented-artifact-cleanup`: topology-owned classification,
  inode-checked locked unlink, parent-directory synchronization, idempotence,
  and fail-closed refusal of unsafe or non-empty orphan artifacts.
- `v0.9.14-phase-5-segmented-retention-pruning`: full primary restart gate,
  bounded backup scanning, cross-suffix cryptographic dependency protection,
  excess-manifest-first deletion, and post-prune restart evidence.
- `v0.9.15-phase-5-segmented-catalog-compaction`: checkpoint-rooted two-entry
  catalog publication, manifest-last authority switch, full post-switch
  reconstruction, retained full-catalog fallback, and no physical deletion.
- `v0.9.16-phase-5-segmented-compaction-failure-campaign`: all 16 composed
  process-crash boundaries and 20 returned-failure operations, with exact
  old/new authority selection and physical segment preservation.
- `v0.9.17-phase-5-segmented-reclamation-plan`: bounded read-only authority and
  canonical-segment inventory, conservative dependency protection, explicit
  ambiguity refusal, and no filesystem mutation.
- `v0.9.18-phase-5-segmented-reclamation-executor`: one oldest candidate per
  call, pre/post restart proofs, inode-checked exclusive lock and unlink,
  parent-directory synchronization, and active-writer continuity.
- `v0.9.19-phase-5-segmented-reclamation-failure-campaign`: seven abrupt-exit
  boundaries and seven returned operations spanning restart, writer reopen,
  locked unlink, directory durability, and deterministic fresh recovery.
- `v0.9.20-phase-5-bounded-segmented-reclamation`: explicit non-zero segment
  and byte run bounds, newest-candidate retention, per-candidate transaction
  revalidation, idempotence, and fail-fast partial-progress reporting.
- `v0.9.21-phase-5-storage-qualification-record`: durable isolated experiment
  records, path/state/candidate/boot binding, same-boot rejection, read-only
  post-reboot outcome verification, and test-fixture-only pause boundaries.
- `v0.10.0-phase-6-interpretation-export-gate`: optional value-only Kinetic LOB
  gate and owner-thread snapshot seam.
- `v0.10.1-phase-6-kinetic-contract`: complete normalized event records,
  transition/commit metadata, quality/control records, Kinetic sequencing,
  snapshot-ready markers, and integrity metrics.
- `v0.10.3-phase-6-pre-ipc-hardening`: removes the ambiguous applied-event
  helper, makes overflow resynchronization explicit, binds snapshot reset to
  complete source identity, externalizes feed/channel/trading-day identity,
  adds the export gate, dedicated SPSC transport, fail-closed overflow/resync
  state, owner-thread coherent snapshot writer, export-path performance
  qualification benchmark, and additive runtime configuration.
- `v0.10.4-phase-6-interpretation-wire-codec`: versioned portable framing for
  interpretation events and snapshot streams, strict field validation,
  bounded stream walking, and truncation/corruption evidence without enabling
  network transport.
- `v0.10.5-phase-6-interpretation-consumer`: transport-neutral consumer state,
  exact snapshot-to-live sequence anchoring, bounded snapshot validation,
  duplicate/gap/source detection, and sticky resynchronization semantics.
- `v0.10.6-phase-6-unix-interpretation-transport`: partial-read stream
  decoder, private Unix-domain publisher/client, bounded non-blocking output,
  safe endpoint ownership, and disconnect-on-backpressure semantics.
- `v0.10.7-phase-6-gate-transport-bridge`: explicit export-gate pump, exact
  snapshot/marker/live ordering, stale-generation discard accounting, and
  owner-thread snapshot integration against the Unix transport.
- `v0.10.8-phase-6-runtime-transport-integration`: opt-in Unix stream runtime
  configuration, control/replay-loop servicing, automatic client snapshot
  barrier, and Prometheus transport health metrics.
- `v0.10.9-phase-6-control-protocol-contract`: bounded versioned control
  request/response frames for ping, resynchronization requests, and
  acknowledgements, with explicit request identity and sequence semantics;
  no control socket or remote authority is enabled yet.
- `v0.10.10-phase-6-local-control-endpoint`: separate private 0600 Unix
  control server/client, bounded non-blocking server I/O, timeout-bounded
  client requests, owner-thread dispatch, correlation checks, and explicit
  runtime configuration for control servicing.
- `v0.10.11-phase-6-control-plane-metrics`: stable Prometheus counters and
  gauges for control requests, responses, clients, malformed requests,
  handler failures, backpressure disconnects, and active connection state.
- `v0.10.12-phase-6-replay-window-foundation`: opt-in bounded retention of
  canonical interpretation event frames, exact contiguous range checks,
  oldest-frame eviction, snapshot-boundary resets, and explicit out-of-window
  failure semantics; replay transport remains disabled.
- `v0.10.13-phase-6-replay-control-contract`: control schema v2 with explicit
  replay requests, availability status, and first/last/count metadata for the
  retained range; no replay endpoint is activated yet.
- `v0.10.14-phase-6-replay-endpoint`: bounded one-shot Unix replay server and
  client, complete-range delivery, response correlation, strict event sequence
  validation, and fail-closed unavailable/backpressure behavior; runtime
  activation remains the next lot.
- `v0.10.15-phase-6-replay-runtime-integration`: explicit replay endpoint
  configuration, startup validation, owner-loop servicing, Prometheus counters,
  and runtime configuration coverage; remote security and network deployment
  remain future hardening work.
- `v0.10.16-phase-6-replay-unavailability-reasons`: response schema v3 uses
  the former reserved byte for typed disabled, empty, window, resource-limit,
  and invalid-history outcomes; runtime preserves the replay-history error
  instead of collapsing every failure into a generic unavailable response.
- `v0.10.17-phase-6-replay-batch-validator`: transport-neutral complete-batch
  validation for correlation, acknowledged base, bounded cardinality and bytes,
  exact metadata, canonical event frames, contiguous sequences, and stable
  source identity; the Unix client now delegates final acceptance to it.
- `v0.10.18-phase-6-consumer-replay-recovery`: complete prevalidation followed
  by a bounded consumer `Replay` transaction, sticky snapshot fallback on any
  failure, recovery counters, and end-to-end continuation at the next live
  kinetic sequence.
- `v0.10.19-phase-6-client-recovery-state-machine`: transport-neutral explicit
  replay, snapshot fallback, acknowledgement, and failure transitions with a
  last-safe sequence and bounded aggregate session counters; socket ownership
  remains outside the policy machine.
- `v0.10.20-phase-6-unix-recovery-client`: bounded Unix session owner that
  coordinates live polling, transactional replay, and correlated sequence
  acknowledgement while pausing the live stream during recovery.
- `v0.10.21-phase-6-complete-local-recovery`: automatic snapshot fallback after
  replay unavailability, authoritative snapshot acknowledgement, duplicate
  live-backlog continuation, and end-to-end recovery session counters.
- `v0.10.22-phase-6-client-reconnect-policy`: transport-neutral monotonic-time
  reconnect policy with session generations, exponential saturated backoff,
  attempt and elapsed-time budgets, and fail-closed invalid transitions.
- `v0.10.23-phase-6-unix-client-supervisor`: non-blocking long-running Unix
  session owner that closes failed generations, executes scheduled reconnects,
  requires a fresh snapshot, and preserves process-lifetime recovery counters.
- `v0.10.24-phase-6-client-liveness-metrics`: correlated control heartbeats,
  fail-closed server-sequence validation, reconnect on liveness loss, and a
  stable low-cardinality Prometheus rendering for the client supervisor.
- `v0.10.25-phase-6-operable-interpretation-client`: dedicated local client
  process with strict independent configuration, bounded supervised event loop,
  signal shutdown, JSON lifecycle events, and atomic Prometheus textfile output.
- `v0.10.26-phase-6-transactional-delivery-contract`: typed application-facing
  delivery callbacks, atomic snapshot and replay transaction boundaries,
  abort-on-rejection behavior, sticky failure state, and generation reset
  semantics without coupling delivery to a transport.
- `v0.10.27-phase-6-validated-delivery-integration`: stream frames reach the
  sink only after semantic acceptance, replay batches publish atomically,
  duplicate and invalid data remain invisible, and sink failure forces either
  snapshot fallback or a fresh transport generation.
- `v0.10.28-phase-6-bounded-delivery-readiness`: preallocated SPSC downstream
  handoff, atomic multi-record publication, explicit pressure rejection,
  queue telemetry, and readiness that requires transport, recovery, and
  delivery health.
- `v0.10.29-phase-6-delivery-record-codec`: portable integrity-checked
  downstream framing with typed transaction identity, canonical protocol
  payload reuse, strict size bounds, exact stream consumption, and no host ABI
  exposure.
- `v0.10.30-phase-6-transactional-delivery-file`: independent semantic file
  scanning, commit-gated visitors, exclusive bounded append, explicit sync
  modes, safe incomplete-tail repair, and strict refusal of committed-prefix
  corruption.
- `v0.10.31-phase-6-async-file-output`: opt-in standalone durable output,
  dedicated bounded drain worker, clean shutdown flush, startup tail repair,
  sticky output failure, explicit exit status, and queue/file Prometheus
  telemetry.
- `v0.10.32-phase-6-streaming-delivery-writer`: transaction records are written
  incrementally to an invisible file tail, commit advances the durable visible
  boundary only after semantic validation and synchronization, and explicit
  abort truncates exactly to the preceding committed boundary.
- `v0.10.33-phase-6-streaming-delivery-queue`: bounded SPSC record streaming,
  transactions larger than ring capacity, bounded producer pressure waiting,
  and a physically reserved rollback command slot for every accepted prefix.
- `v0.10.34-phase-6-streaming-file-output`: the standalone file sink drains
  streaming records and ordered rollback commands, transaction and ring bounds
  are independent, and producer wait/timeout telemetry is operational.
- `v0.10.35-phase-6-streaming-delivery-scan`: incremental transaction
  validation retains only exact uniqueness indexes, commit-gated visitors use
  a shared-lock second pass, and transaction payloads are never accumulated.
- `v0.10.36-phase-6-delivery-io-failure-campaign`: a production-inaccessible
  observer covers every write, sync, truncate, repair, and creation operation;
  deterministic returned failures preserve scanner-defined authority.
- `v0.10.37-phase-6-delivery-crash-campaign`: child-process exits at record,
  commit, abort, and repair boundaries prove complete-or-repairable restart
  behavior and idempotent recovery after an interrupted repair.
- `v0.10.38-phase-6-segmented-delivery-foundation`: canonical segment paths,
  bounded double-hash inspection, exact SHA-256-chained descriptors, and
  read-only catalog validation enforce file, source, and Kinetic continuity
  without activating runtime rotation or catalog publication.
- `v0.10.39-phase-6-delivery-segment-catalog-codec`: portable fixed-size
  descriptors, bounded format-1 decoding, internal and full-artifact SHA-256,
  exhaustive truncation/corruption rejection, and shared authority validation;
  filesystem publication and runtime rotation remain disabled.
- `v0.10.40-phase-6-delivery-catalog-publication`: private temporary files,
  synchronized retained authority, atomic primary replacement, parent-directory
  durability, bounded restoration, and test-only verification boundaries;
  runtime rotation remains disabled pending the complete failure campaign.
- `v0.10.41-phase-6-delivery-catalog-failure-campaign`: eight abrupt-exit
  boundaries and ten returned-operation failures prove exact old-or-new
  process-visible authority and successful publication recovery after every
  interruption; target-storage power-loss qualification remains separate.
- `v0.10.42-phase-6-delivery-segment-rotation`: a non-blocking rotation lease,
  exact old-topology verification, durable retry-safe empty successor,
  seal-and-append catalog transition, retained authority publication, and
  exact post-switch verification establish the offline rotation transaction;
  runtime use remains disabled until the asynchronous writer can quiesce.
- `v0.10.43-phase-6-delivery-rotation-failure-campaign`: cryptographic
  append-only verification permits repeated rotation after the active file
  grows; 14 abrupt-exit boundaries and 15 returned-operation failures prove
  old-or-new catalog authority, exact topology, and retry convergence across
  the composed successor and catalog transaction.
- `v0.10.44-phase-6-async-delivery-rotation-handoff`: the asynchronous sink
  gains serialized admission closure, bounded producer quiescence, complete
  queue drain and file sync, writer release, verified storage rotation,
  successor reopen, worker restart, and monotonic cross-segment telemetry;
  configuration and automatic policy remain disabled.
- `v0.10.45-phase-6-delivery-active-authority`: a primary-only restart selector
  restores the catalog identity, verifies every sealed file and the active
  append-only prefix, and returns the exact reopen path and observed descriptor;
  rotation consumes the same invariant while retained fallback remains blocked
  pending a higher-level generation binding.
- `v0.10.46-phase-6-async-delivery-rotation-failure-campaign`: five runtime
  handoff boundaries plus all 14 durable crash boundaries and 15 returned
  storage failures prove exact old-or-new authority; every case selects the
  primary, starts a fresh asynchronous sink, resumes live output, and completes
  a subsequent verified rotation.
- `v0.10.47-phase-6-delivery-segment-bootstrap`: a shared topology lease,
  durable empty segment-0 creation, retained generation-1 publication, exact
  primary reselection, idempotent existing-authority behavior, and conservative
  rejection of orphaned or ambiguous artifacts establish the first-authority
  transaction required before segmented client activation.
- `v0.10.48-phase-6-delivery-bootstrap-failure-campaign`: 12 abrupt process
  exits and 11 returned-operation failures cover every reachable segment and
  catalog bootstrap boundary; each case retries to an exact generation-1
  authority with the expected initialize-or-select outcome and no temporary
  artifact.
- `v0.10.49-phase-6-delivery-active-tail-recovery`: the shared topology lease
  now protects sealed-history verification, exclusive no-create opening of the
  selected active file, scanner-defined incomplete-tail or transaction repair,
  durable truncation, and complete primary reselection before restart can
  consume the recovered path.
- `v0.10.50-phase-6-client-segmented-delivery-startup`: opt-in client
  configuration composes recovery-or-bootstrap with the asynchronous sink,
  enforces mutually exclusive flat and segmented authority, rejects unsafe
  durability settings, and proves idempotent startup plus interrupted-
  transaction repair; automatic rotation remains disabled.
- `v0.10.51-phase-6-delivery-active-segment-telemetry`: the asynchronous sink
  exposes active-segment records and committed bytes independently from the
  process-lifetime persisted-record counter, publishes rotation failures, and
  exports all three through the client Prometheus surface; this supplies the
  stable observation boundary required by an automatic rotation policy.
- `v0.10.52-phase-6-delivery-rotation-policy`: a transport-independent event-
  loop policy converts active-segment telemetry into deterministic rotation
  decisions, defers while producer transactions are open, rate-limits failed
  attempts with saturating monotonic deadlines, and keeps explicit decision
  and outcome counters; runtime activation remains a separate integration.
- `v0.10.53-phase-6-client-automatic-delivery-rotation`: opt-in byte-threshold
  configuration activates the pure policy between supervisor ticks, refuses
  transaction races, performs the fully verified asynchronous handoff, logs
  the published catalog generation, retries only pre-handoff transient
  refusals, and exits fail-closed after any authority-sensitive failure.
- `v0.10.54-phase-6-delivery-rotation-observability`: successful handoffs are
  counted only after worker restart and admission reopen; Prometheus now
  distinguishes successful and failed rotations and exposes the active
  producer-transaction gauge that explains policy deferral.
- `v0.10.55-phase-6-client-automatic-rotation-failure-campaign`: a call-only
  verification hook drives the real client event loop through 19 abrupt-exit
  boundaries and 15 returned storage failures; every case proves the expected
  old-or-new catalog generation, fatal delivery exit code where applicable,
  restart selection, and convergence through two subsequent automatic
  rotations to a fully verified generation-3 topology.
- `v0.10.56-phase-6-delivery-catalog-capacity-guard`: the codec exposes the
  effective descriptor capacity, segmented startup seeds live capacity
  telemetry, rotation refreshes it from primary authority, and exhaustion is
  refused before admission closure or writer release; complete historical
  output remains untouched pending an explicit chained-catalog design.
- `v0.10.57-phase-6-client-rotation-policy-metrics`: atomic textfile
  publication now appends unlabeled automatic-policy enablement, evaluation,
  request, outcome, transaction-deferral, and backoff-deferral counters,
  separating control decisions from sink-level rotation mechanics.
- `v0.10.58-phase-6-supervisor-test-determinism`: supervisor integration
  evidence now waits on the asynchronous persistence boundary before asserting
  active-segment telemetry, removing a scheduler-dependent test race without
  changing runtime behavior or weakening any delivery assertion.
- `v0.10.59-phase-6-delivery-catalog-chain-codec`: a deterministic, bounded,
  little-endian format now describes immutable catalog epochs and one active
  catalog through contiguous global segment ranges and a SHA-256 digest chain;
  exhaustive corruption and limit tests establish the pure codec while
  filesystem publication, migration, and runtime activation remain deferred.
- `v0.10.60-phase-6-delivery-catalog-chain-verifier`: a non-mutating verifier
  recomputes canonical artifact identities, binds every catalog generation and
  segment range to the chain, enforces sealed-versus-active epoch roles, and
  proves digest plus source-sequence continuity across catalog boundaries under
  a global byte limit; segment-file I/O and runtime activation remain deferred.
- `v0.10.61-phase-6-delivery-catalog-chain-file-verifier`: exact quiescent,
  read-only verification now scans and hashes every segment referenced by a
  valid artifact graph, detects concurrent file change through before/after
  digests, reports the precise failing catalog and segment, and rejects active
  append-prefix drift; chain publication and runtime activation remain deferred.
- `v0.10.62-phase-6-delivery-catalog-chain-publication`: a retained-file
  publisher validates the complete chain before mutation, durably synchronizes
  temporary and predecessor artifacts around atomic publication, restores a
  bounded exact-byte identity, and exposes deterministic test seams; runtime
  authority selection and epoch transitions remain deferred.
- `v0.10.63-phase-6-delivery-catalog-chain-failure-campaign`: eight abrupt
  process exits and ten returned I/O failures prove deterministic old-or-new
  primary visibility around the atomic rename and successful convergence to a
  later generation; multi-artifact epoch sealing and runtime selection remain
  deferred.
- `v0.10.64-phase-6-delivery-catalog-chain-authority`: read-only selection
  restores only the named chain and deterministic epoch primaries, verifies
  the complete artifact graph plus sealed files exactly, preserves append-only
  active-tail recovery, and refuses implicit backup promotion; runtime wiring
  and the epoch-seal transaction remain deferred.
- `v0.10.65-phase-6-delivery-catalog-generation-paths`: deterministic catalog
  paths now include epoch and generation, enabling immutable copy-on-write
  sealed replacements and a new active catalog to coexist with the old
  authority until the chain rename; this removes an unsafe in-place overwrite
  from the forthcoming epoch-seal protocol.
- `v0.10.66-phase-6-delivery-catalog-epoch-transition-plan`: a pure planner
  converts a selected capacity-full authority into canonical sealed-catalog,
  next-active-catalog, and next-chain identities, then verifies the complete
  proposed graph; no filesystem mutation or authority switch occurs.
- `v0.10.67-phase-6-delivery-catalog-epoch-transaction`: an exclusive
  quiescent transaction durably creates the empty successor, prepares and
  restores both generation-qualified catalogs, verifies the proposed graph,
  publishes the retained chain last as the sole commit point, and reselects
  exact final authority; conflicting pre-existing artifacts fail closed.
- `v0.10.68-phase-6-delivery-catalog-epoch-transaction-failures`: six abrupt
  exits and twenty-seven returned I/O failures prove old-or-new chain
  authority at every multi-artifact boundary, exact restart selection, and
  retry convergence from every pre-commit failure.
- `v0.10.69-phase-6-delivery-catalog-chain-rotation-plan`: a pure copy-on-write
  planner closes the pre-runtime gap for ordinary rotations inside an epoch:
  it advances the active catalog generation and digest together with the chain
  generation, appends the digest-linked successor, and verifies the complete
  proposed graph without mutating filesystem authority.
- `v0.10.70-phase-6-delivery-catalog-chain-rotation-transaction`: the
  exclusive intra-epoch transaction durably prepares the successor and new
  active catalog generation, verifies the graph, commits the chain last, and
  reselects exact authority; shared hardened primitives remove duplication
  with the epoch transaction.
- `v0.10.71-phase-6-delivery-catalog-chain-rotation-transaction-failures`:
  five abrupt exits and twenty-one returned I/O failures prove old-or-new
  chain authority at every intra-epoch transaction boundary, exact restart
  selection, and retry convergence from every pre-commit failure.
- `v0.10.72-phase-6-async-delivery-catalog-chain-rotation`: the asynchronous
  writer handoff selects chain authority only after a quiescent drain, routes
  below-capacity catalogs through within-epoch rotation and full catalogs
  through epoch transition, then reopens the exact successor and resumes
  monotonic telemetry.
- `v0.10.73-phase-6-async-delivery-catalog-chain-rotation-failures`:
  twenty-one process crashes and forty-eight returned I/O failures compose the
  asynchronous handoff with both capacity routes, prove exact old-or-new chain
  authority, and resume output through a freshly selected sink in every case.
- `v0.10.74-phase-6-delivery-catalog-chain-bootstrap`: an exclusive chain-last
  startup transaction initializes a fresh generation-qualified authority,
  migrates an explicitly distinct standalone catalog copy-on-write, or selects
  an existing chain idempotently; legacy artifacts remain unchanged and
  conflicting prepared identities fail before authority publication.
- `v0.10.75-phase-6-delivery-catalog-chain-bootstrap-failures`: thirty-six
  abrupt exits and twenty-nine returned I/O failures qualify fresh and
  migration bootstrap at every exercised persistence stage, prove the chain
  rename as the sole authority switch, preserve the standalone source, and
  converge through the public restart path.
- `v0.10.76-phase-6-delivery-catalog-chain-recovery`: exclusive startup
  recovery now verifies the named chain, immutable catalog graph, and sealed
  topology before repairing only a scanner-classified incomplete active-tail
  transaction, then reselects the exact pre-repair authority identities.
- `v0.10.77-phase-6-interpretation-client-chained-delivery`: explicit client
  configuration now selects fresh, migrated, or existing chained authority;
  startup composes exclusive recovery with chain-last bootstrap, and automatic
  rotation routes through within-epoch or epoch-transition handoff without
  changing the existing flat and standalone defaults.
- `v0.10.78-phase-6-client-chain-capacity-and-beta-gate`: client configuration
  now bounds active-catalog segment capacity, and the end-to-end runtime test
  proves both within-epoch rotation and epoch transition; explicit deterministic
  beta exit criteria separate local usability from external production gates.
- `v0.10.79-phase-6-client-chained-rotation-failure-campaign`: twenty-one
  abrupt process exits and forty-eight returned I/O failures now exercise both
  chain-rotation routes through `run_interpretation_client`, prove exact
  old-or-new authority after every commit seam, and require uninstrumented
  runtime restart plus a subsequent rotation to converge.
- `v0.10.80-phase-6-client-operability-evidence`: atomic Prometheus output now
  preserves delivery mode, startup authority outcome, exact generation and
  epoch, route-specific rotation results, terminal reason, and exit code even
  for pre-supervisor fail-closed startup; focused tests cover startup refusal,
  reconnect exhaustion, rotation failure, and clean stop.
- `v0.10.81-deterministic-usable-beta`: closes the local beta gate with one
  pinned canonical replay digest across Release and ASan/UBSan, 131 tests in
  both configurations, install and package validation, active Release
  assertions for the capacity stress test, and a null-safe failed-writer state
  after segmented reclamation reopen failures.

Future version names are assigned when a coherent implementation lot is scoped;
they are not promises of semantic-version compatibility before schemas stabilize.
