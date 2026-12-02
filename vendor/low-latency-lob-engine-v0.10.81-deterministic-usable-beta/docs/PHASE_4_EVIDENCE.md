# Phase 4 evidence

## Status

Phase 4 is in progress. Version `v0.5.0` establishes the session sequence and
recovery-validation foundation. Version `v0.5.1` adds the preallocated bounded
message-storage primitive required for live buffering. State-machine
integration and controlled drain are added in `v0.5.2`. Version `v0.5.3`
retains per-message live capture provenance across deferred drain. Scheduled
retry policy is introduced as a standalone bounded component in `v0.5.4`;
`v0.5.5` connects it to the live owner loop, readiness, and metrics. Session
control semantics are added to the tracker in `v0.5.6`; `v0.5.7` connects them
to ingestion, runtime recovery, and engine validity. `v0.5.8` adds the
same-channel replacement guard. Replacement activation and full rebuild
orchestration gain a bounded coordinator in `v0.5.9`; shadow-state construction
and pipeline adoption follows in `v0.6.0`. `v0.6.1` adds complete-feed shadow
construction and repeated-generation ownership; trusted-source transport and
automatic runtime triggering remain open.

Version `v0.6.2` adds a transport-neutral complete-feed cursor and runner. The
source owns bounded I/O, while the runner rechecks the coordinator deadline
after every return and drives begin, packet ingestion, terminal position
verification, and commit. Runtime periodic and shutdown snapshots now resolve
the pipeline's active engine rather than the original startup object. Live
activation intentionally remains fail-closed because snapshot format 2 omits
the stock directory and other authoritative Phase 3 state.

Runner tests cover successful source open/read/complete orchestration, exact
replacement-session selection, cumulative metrics, no-op without a pending
replacement, and terminal source-read failure without authorization. The
complete Release suite passed all 51 registered tests; runner/owner, metrics,
and end-to-end adoption tests also passed under ASan/UBSan.

## Session sequence contract

Every observed MoldUDP64 session owns an independent state machine with the
following observable states:

- `Uninitialized`: no identity or sequence has been accepted;
- `Active`: sequence continuity is currently proven;
- `Recovering`: a complete missing range is being staged;
- `Compromised`: best-effort replay continued after failed recovery;
- `Quarantined`: authoritative processing is terminally blocked;
- `Closed`: no later data is accepted.

Session identity is bound once and cannot be changed. The multi-session
registry has a fixed maximum size reserved at construction. A new session past
that capacity is rejected without growing the registry or altering existing
session state.

## Complete-range recovery staging

Recovery providers remain synchronous at this boundary, but they no longer
deliver directly into decoding or engine mutation. Every returned message is
first copied into a bounded batch. The tracker validates:

- the requested message count against the configured message bound;
- aggregate payload bytes against the configured byte bound;
- exact first sequence and strict increment-by-one ordering;
- non-null storage for non-empty payloads;
- exact complete-range delivery before any downstream callback runs;
- an explicit provider success result;
- positive downstream acknowledgement for every staged message.

Partial, out-of-order, oversized, malformed, or provider-failed responses never
deliver a recovered prefix. In strict mode they leave the expected sequence at
the pre-gap boundary and quarantine only the affected tracker. In best-effort
mode the tracker advances past the observed live message but remains
`Compromised`; a later successful recovery cannot erase that prior loss.

Downstream delivery exceptions quarantine or compromise the session according
to policy. Because downstream state mutation is not transactional yet, a
delivery failure may leave diagnostic partial state, but that state cannot be
considered authoritative. Full rebuild orchestration will replace it in a later
Phase 4 lot.

## Pipeline policy

`STOP_ON_GAP` selects strict recovery failure handling. With buffering disabled,
the live message that reveals an unrecovered gap is not decoded or applied and
the shared engine is quarantined. With `buffer_during_recovery` enabled, a
retryable provider failure instead retains that message and later live messages
while the tracker and engine remain `Recovering`.

`APPLY_AND_MARK_INVALID` remains an explicit offline analysis policy. It may
apply the observed live message after failed recovery, but the tracker becomes
`Compromised` and engine validity becomes `Recovering`, so transition results
cannot authorize official publication.

MoldUDP64 End-of-Session controls close an already-known session tracker.

## Bounded message storage

`BoundedMessageBuffer` owns a fixed descriptor table and byte arena allocated
at construction. Insertion and contiguous draining perform no allocation. The
buffer accepts out-of-order arrival while draining only the exact expected
sequence. It distinguishes byte-identical duplicates from contradictory reuse
of the same sequence number.

Message-count and aggregate-byte saturation are separate explicit outcomes.
Rejected downstream delivery retains the message and expected sequence.
Consumed arena regions are compacted with overlap-safe moves, allowing the
configured byte budget to be reused without growth. Empty payloads and the
maximum 64-bit sequence are handled explicitly.

The primitive is deliberately not connected to live ingestion in `v0.5.1`.
That integration changes session transition semantics and is isolated in the
next versioned lot.

## Live recovery buffering and controlled drain

Version `v0.5.2` adds an authoritative message boundary that owns delivery of
both recovered and live data. On a retryable provider failure, the triggering
live message is copied into the session buffer before control returns. Later
messages may arrive out of order and remain unapplied until an explicit
`retry_session()` call.

Retry first drains any late live messages that now close the gap. If a hole
remains, the exact missing range is staged from the provider, acknowledged by
the decoder and engine, then followed by a contiguous buffered drain. A
contradictory duplicate, buffer saturation, invalid payload, or downstream
rejection causes terminal quarantine. Provider failure or an incomplete range
leaves the session pending for the scheduler connected in `v0.5.5`.

Engine state becomes `Recovering` as soon as a message is buffered. Publication
is now blocked for `Initializing`, `Recovering`, `Rebuilding`, `Quarantined`,
and `Closed` state. A recovered Start-of-Market event cannot promote validity
mid-drain. Once every tracked session is authoritative, `complete_recovery()`
runs the deep consistency audit before the engine returns to `Valid`. Recovered
and buffered historical mutations are therefore never emitted as fresh official
events; consumers will use the later snapshot/replay publication contract.

This path remains an explicit opt-in. Runtime configuration and bounded retry
orchestration are available from `v0.5.5`.

## Buffered capture provenance

Version `v0.5.3` stores the optional capture timestamp in each preallocated
live-buffer descriptor. The value remains associated with its message through
out-of-order insertion, arena compaction, duplicate detection, and deferred
control-plane drain. The pipeline reconstructs the original `SourceContext`
before adapter decoding, so retained auxiliary state and downstream diagnostics
observe the actual packet capture time rather than the retry time.

Only live messages expose this metadata while the tracker owns their delivery,
whether immediate or buffered. Messages returned by the recovery provider have
no fabricated live capture timestamp, including when the provider succeeds on
the first synchronous request. For byte-identical duplicate sequence numbers,
the first accepted payload and its timestamp remain authoritative; a
contradictory payload still quarantines the session.

## Bounded retry scheduler foundation

Version `v0.5.4` adds a deterministic per-session control-plane scheduler.
Every slot is allocated at construction and stores a fixed-width MoldUDP64
session identity. Observing the same pending session is idempotent. New sessions
past the configured capacity are rejected explicitly.

The initial synchronous provider request remains owned by `SequenceTracker`.
The scheduler governs only additional attempts: the first retry waits for the
configured initial delay, subsequent pending outcomes double that delay up to a
configured ceiling, and both retry count and total elapsed time are bounded.
Success releases the slot. Budget exhaustion or any non-retryable outcome leaves
a sticky blocked identity, preventing later packets from silently resetting the
budget. Time arithmetic saturates on overflow and tolerates a defensive
backwards-clock observation without unsigned underflow.

Version `v0.5.4` deliberately leaves runtime wiring to the next independently
reviewable lot.

## Runtime retry integration

Version `v0.5.5` adds validated opt-in configuration for live-buffer capacity,
additional retry count, initial and maximum backoff, and maximum elapsed time.
The policy is accepted only in live strict-gap mode. Existing terminal
stop-on-gap behavior remains the default when buffering is disabled.

The multicast receiver invokes a control callback from the same thread that
owns pipeline and engine mutation. It polls at the smaller of 250 ms and the
initial retry delay only while normal socket receive semantics remain active.
No recovery worker can race live ingestion. Repeated pending notifications are
idempotent, and retries continue during feed silence.

Readiness becomes false as soon as recovery is scheduled. It returns only when
the scheduler has no pending session, every tracker is authoritative, engine
consistency has passed, and durability remains intact. Retry-budget exhaustion,
scheduler-capacity failure, terminal delivery failure, or callback exception
marks health and readiness unhealthy, stops live ingestion, and prevents a
shutdown snapshot of non-authoritative state.

Prometheus exports aggregate pending-session, retry-attempt, recovered-session,
budget-exhaustion, and terminal-failure metrics without unbounded labels.

## Transport control sequence continuity

Version `v0.5.6` teaches the session tracker to treat the sequence in a
MoldUDP64 heartbeat or End-of-Session
as the next expected message, not as a consumed ITCH message. An equal position
confirms continuity, a lower position is counted as stale without moving state,
and a higher position enters the same bounded recovery path as a data gap.

A control-discovered gap can connect directly to later buffered live data.
End-of-Session closure is retained as pending state and occurs only after every
earlier sequence has been recovered and acknowledged. Repeated controls during
recovery are idempotent, and independent sessions retain separate control
positions.

## Transport control pipeline integration

Version `v0.5.7` routes parsed controls through the multi-session tracker.
Pending control gaps notify the existing owner-thread retry scheduler, while
normal controls remain transport metadata and are never sent to the ITCH
adapter. Session-capacity and terminal recovery failures follow the same
quarantine policy as data packets.

The pipeline marks engine validity `Recovering` before any synchronous
provider callback for a known forward gap. Recovered and gap-triggering
historical mutations therefore cannot publish while the engine is still
nominally `Valid`. A synchronous success restores validity only after all
sessions are authoritative and the deep consistency audit passes.

## Same-channel session replacement guard

Version `v0.5.8` binds one fixed-width MoldUDP64 identity to a configured live
channel. A different identity is a new sequence domain and is blocked before
tracker lookup, recovery requests, decoding, or book mutation. The first
replacement candidate is retained without allocation; repeated, contradictory,
and late packets cannot change it or regain authority.

Detection is sticky even after a clean End-of-Session because EOS does not prove
that retained book state is valid for the new transport domain. The guard
exposes an explicit post-rebuild authorization seam, but ingestion does not call
it. Live runtime marks health and readiness failed and stops receive.

## Channel rebuild coordinator

Version `v0.5.9` turns a blocked replacement into a single-generation rebuild
transaction. It accepts only contiguous source batches within configured
message and elapsed-time limits, requires an exact terminal source position,
authoritative state, a successful consistency audit, and a deterministic state
digest before exposing a commit ticket. Swap rejection is retryable while an
exception, discontinuity, exhausted bound, changed guard, or invalid evidence
fails sticky without authorizing the candidate session.

## Evidence

Version `v0.6.1` adds `ChannelRebuildOwner`, a single-threaded control-plane
owner that allocates an engine, directory, and production ingestion pipeline
isolated from the active channel. It accepts only the coordinator's replacement
session at the exact next position, accounts data batches within coordinator
bounds, rejects any malformed/unsupported/rejected decode, and derives authority,
consistency, and digest evidence from the rebuilt state itself. Its adopted
generation remains alive until a later verified swap has redirected the active
pipeline, after which the superseded owned state is safely retired.

The dedicated test covers complete packet ingestion, publication only after
adoption, exact live continuation, two consecutive session replacements, safe
generation retirement, wrong-session rejection, discontinuity rejection, and
absence of active-state changes on failure. The complete Release suite passed
all 51 registered tests; the owner, sequence, and end-to-end adoption tests also
passed under ASan/UBSan.

Version `v0.6.0` adds a retry-safe pipeline commit seam. Before any pointer is
rebound it requires a `Valid`, deeply consistent engine whose digest equals the
coordinator ticket, plus a stock directory bijective with the engine's internal
instrument identifiers. Sequence trackers are replaced only after a candidate
tracker is fully constructed; retired counters and observed-session totals stay
monotonic. Both adapters are rebound before the candidate session is authorized.

Focused tests reject an incomplete directory without changing active state,
retry the same verified commit successfully, resume at the exact next sequence,
mutate only the adopted engine, emit through its attached publication channel,
and preserve pre-rebuild sequence counters. The complete Release suite passed
all 50 registered tests; sequence reset and end-to-end adoption also passed
under ASan/UBSan.

Focused tests cover complete staging before delivery, downstream rejection,
incomplete and out-of-order provider responses, message and byte saturation,
provider failure
after a partial callback, sticky best-effort compromise, identity mismatch,
terminal close, bounded session capacity, and isolation of tracker states.

Pipeline integration tests prove that strict mode skips the gap-triggering
message and quarantines the engine, while best-effort mode remains
non-authoritative after continuing. The complete `v0.5.0` Release suite passed
all 46 registered tests. Four focused ASan/UBSan tests passed across session
staging, pipeline policy, legacy recovery guarantees, and restart correctness.

The `v0.5.1` buffer tests cover reordering, contiguous drain, duplicate and
conflicting payloads, count and byte saturation, invalid pointers, downstream
rejection, compaction and capacity reuse, empty messages, and sequence-space
exhaustion. The complete Release suite passed all 47 registered tests; the
buffer and adjacent session state-machine tests both passed under ASan/UBSan.

The `v0.5.2` state-machine tests cover transient provider failure, out-of-order
live arrival, late live gap closure without another provider call, controlled
provider retry, contiguous drain, contradictory duplicates, count saturation,
and downstream rejection. End-to-end evidence proves buffered orders remain
absent before retry, are applied without publication while recovering, pass the
deep consistency gate, and are followed by normal publication only after
validity returns to `Valid`. The complete Release suite passed all 47 registered
tests; four focused ASan/UBSan tests passed for buffer storage, session state,
engine validity/publication, and full pipeline integration.

The `v0.5.3` storage test forces byte-arena compaction around out-of-order
messages and proves sequence-to-timestamp association is preserved. The session
test distinguishes provider replay from buffered-live provenance during the
same retry. End-to-end PCAP evidence verifies that a buffered Nasdaq trading
status retains its original nanosecond capture timestamp after engine recovery.
The complete Release suite passed all 47 registered tests; the buffer, session,
and end-to-end pipeline tests also passed under ASan/UBSan.

The `v0.5.4` scheduler test covers exact due times, exponential progression,
successful release, duplicate observation, attempt exhaustion, elapsed-time
exhaustion without a late provider call, terminal provider failure, capacity
exhaustion, invalid identity, and invalid configuration rejection. The complete
Release suite passed all 48 registered tests, and the scheduler test passed
under ASan/UBSan.

The `v0.5.5` integration evidence covers strict configuration validation,
idempotent scheduling from repeated pending messages, due-time-controlled retry,
authoritative-state loss and restoration, terminal callback exceptions, and
the complete aggregate metric vocabulary. The complete Release suite passed
all 48 registered tests; scheduler, end-to-end pipeline, runtime configuration,
and metrics tests passed under ASan/UBSan.

The `v0.5.6` unit tests cover control-led sequence initialization, equal and
stale heartbeats, forward control gaps, target extension during recovery, late
live buffer connection, and deferred End-of-Session close. Its complete Release
suite passed all 48 registered tests, and the session test passed under
ASan/UBSan.

The `v0.5.7` end-to-end tests cover control continuity through complete packets,
stale controls, scheduler-backed heartbeat gaps connected to buffered live
data, and independent session positions. Separate evidence proves immediate
successful recovery cannot publish historical mutations before validity is
restored. The complete Release suite passed all 48 registered tests; session,
end-to-end, and ingestion tests passed under ASan/UBSan.

The `v0.5.8` tests cover first binding, active and post-EOS replacement,
candidate immutability, explicit post-rebuild authorization, invalid identity,
pre-tracker rejection, absence of recovery calls, and engine quarantine. The
complete Release suite passed all 49 registered tests; guard and end-to-end
replacement tests passed under ASan/UBSan.

The `v0.5.9` coordinator tests cover idempotent requests, clean-close metadata,
contiguous batches, exact position and digest tickets, capacity and deadline
failure, invalid authority evidence, retryable swap rejection, exception safety,
and authorization only after successful owner-thread commit. The complete
Release suite passed all 50 registered tests; coordinator and identity-guard
tests passed under ASan/UBSan.

## Current boundaries

- Recovery still runs synchronously on the exceptional ingestion path.
- Live buffering and scheduled retries are connected but remain explicit
  opt-ins until production SoupTCP and fault-campaign evidence is available.
- Replacement detection, complete-feed shadow construction, and verified
  pipeline adoption are implemented. The generic source runner and active-engine
  checkpoint routing are present; concrete source transport and automatic live
  triggering remain blocked on a complete persistence schema.
- The current engine state is shared across configured sessions, so one
  authoritative session failure suppresses the composite publication. Full
  independently owned session-state rebuild and publication policy remain to
  be implemented.
