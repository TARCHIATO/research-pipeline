# Signal Transport Session Handshake

## Purpose

A connected socket is not sufficient authority to publish or consume trading
signals. `SignalSessionSender` and `SignalSessionReceiver` define a bounded,
supervisor-driven handshake that binds one transport instance to one exact
continuity frontier before either data plane becomes active.

This component defines validated in-process messages and state transitions. It
does not choose or implement the control channel. Authentication, authorization,
peer credentials, timeouts and retransmission remain supervisor responsibilities.

## Bound identity

Every offer contains and checks:

- nonzero, monotonically increasing session identity;
- nonzero transport generation;
- signal wire version 1;
- native signal schema 2;
- nonzero output epoch;
- an empty `(0, 0)` continuity seed or a complete non-exhausted publication and
  kinetic sequence seed;
- a semantic FNV-1a checksum over explicit integer fields.

The native structures are not a portable wire ABI. The version-1 control codec
serializes each field explicitly into one fixed 64-byte little-endian frame and
never transmits native padding.

## Portable control frame

Every Offer, Ack and Commit uses a 16-byte header followed by a 48-byte payload.
The header carries magic, protocol version, message type, zero flags, exact
header and payload sizes, and an FNV-1a payload checksum. The message payload
carries its independent semantic checksum, allowing transport corruption and
message-binding corruption to remain distinguishable.

Ack and Commit reserve and require zero for every unused payload byte. Encoding
and decoding stage complete output values and commit only after all contract,
size, flag, reserved-byte and checksum checks pass. No native alignment or
endianness enters the frame.

## Three-message protocol

1. Sender prepares `Offer` and enters `AwaitingAck`.
2. Receiver validates contract, checksum, session freshness and its locally
   expected transport generation; it prepares `Ack` and enters
   `AwaitingCommit`.
3. Sender validates that the Ack binds the exact Offer, prepares `Commit` and
   enters `CommitPrepared`.
4. Receiver validates that Commit binds the exact Ack and becomes `Active`.
5. Only after the supervisor has delivered Commit may the sender call
   `confirmCommitDelivered()` and become `Active`.

The explicit sender confirmation prevents data publication merely because a
Commit object was constructed. The runtime must start receiver polling before
enabling sender pumping after both state machines report active.

## Failure and replay

Malformed, mismatched or out-of-state peer messages latch the affected side
faulted. Recovery is an explicit quiescent operation and retains the last
successfully activated session high-water mark. A clean stop also retains this
mark, so a prior session identity cannot be replayed after reconnect.

Local offer-construction errors and stale local session choices are rejected
without faulting because no peer message has been accepted. Lifetime counters
record attempts, prepared messages, activations, endings, rejections and
recoveries.

## Integration preconditions

Before sending Offer, the supervisor must stop the signal pump, stop receiver
polling, install the intended descriptor generation and obtain an authoritative
continuity seed. Before accepting Commit, it must seed the receiver continuity
gate with the Offer frontier. Any descriptor replacement after Offer invalidates
the handshake and requires a strictly newer session.

`startSessionBoundReceiver` and `startSessionBoundSender` enforce these final
runtime gates for Unix datagrams. Receiver binding requires an active receiver
handshake, a stopped configured receiver, exact descriptor-generation equality
and successful continuity seeding before start. Sender binding requires an
active sender handshake, a stopped configured endpoint, a stopped configured
pump and exact endpoint-generation equality. Receiver binding must complete
before sender binding so no data can target an unseeded consumer.

## Supervised stop and replacement

`UnixDatagramSignalSessionCoordinator` is a single-supervisor-thread control
state machine around both session peers and the concrete Unix data plane. It
activates receiver before sender, requests a pump drain, advances that drain by
at most one frame per call, and ends both session identities only after the pump
is stopped and receiver polling is disabled. No loop, wait or system clock is
hidden in the coordinator.

Transport replacement is accepted only while no session is active, no endpoint
is running and no retained pump frame exists. Both descriptors are installed at
one explicit generation greater than either prior component generation. If the
second installation or pump recovery fails, both descriptors are closed and the
coordinator remains faulted. A later retry jumps both components to a new common
monotonic generation, so a partial replacement can never leave an ambiguous or
permanently divergent transport identity.

## Fault recovery and quarantine

A transport fault may leave one exact frame retained by the pump because its
delivery is unknown. Replacement remains forbidden while that frame is pending.
The supervisor may authorize recovery only for the exact successor of the
failed session's output epoch. Authorization moves the frame into a dedicated,
non-overwritable quarantine slot; the complete wire bytes remain available for
audit or replay and loss is never represented as silent deletion.

After quarantine, transport replacement may proceed, but activation requires a
strictly newer session identity whose Offer carries the authorized recovery
epoch. A stale-epoch handshake is ended before either data-plane component is
started. Before activation, the supervisor must advance the publisher and seed
the publication queue plus wire adapter to that same epoch and authoritative
publication/kinetic frontier. The quarantine slot is intentionally not cleared
by this runtime; durable archival and any later retention release require a
separate audited supervisor contract.

## Archive proof contract

`SignalQuarantineArchiveRequest` binds one quarantine sequence, failed session,
failed transport generation, failed and recovery epochs, exact frame length and
a 64-bit FNV-1a fingerprint of all wire bytes. Its independent semantic checksum
detects metadata mutation before an archive operation is attempted.

`SignalQuarantineArchiveReceipt` binds the request checksum and frame
fingerprint to a nonzero archive identity, nonzero durability token and exact
committed byte count. Validation is transactional and rejects modified metadata,
replayed frame identity, incomplete byte counts, zero durability claims and
checksum corruption. This snapshot deliberately provides no callback, path or
network destination and never releases quarantine storage: selecting and
authorizing the concrete durable sink is a separate deployment decision.

## POSIX durable archive sink

`PosixSignalQuarantineArchive` accepts only a runtime-supplied, pre-opened,
append-only regular-file descriptor. It duplicates the descriptor, applies
close-on-exec, obtains a nonblocking exclusive advisory lock, rejects malformed
existing lengths and derives the next archive identity from the fixed-record
count. The Kinetic engine never selects a path or changes filesystem policy.

Each append is one exact 200-byte little-endian record: a 96-byte metadata
header followed by the complete 104-byte signal wire frame. A single short
write faults the sink because retrying an append could create an ambiguous tail.
The durability receipt is constructed only after the complete write and a
successful `fdatasync()`. Write or sync failure returns no receipt and latches
the sink faulted for explicit operator recovery. This synchronous operation is
strictly control-plane and never enters signal publication or transport polling.
On macOS the stronger `F_FULLFSYNC` operation is used because `fdatasync()` is
not exposed by the selected standard-library feature profile.

`SignalQuarantineArchiveRecord` is the transport-independent canonical codec for
that record. Encoding stages all 200 bytes before publishing output. Decoding
requires the exact size, magic, version, header and frame lengths, zero reserved
bytes, nonzero archive identity and the 64-bit record checksum before rebuilding
the archive request and receipt. It then revalidates the request against the
complete frame and runs the normal signal-wire decoder, so a checksummed archive
record cannot smuggle a semantically invalid native signal into audit or replay.
Every failure preserves the caller's prior decoded output.

## Read-only archive scanner

`PosixSignalQuarantineArchiveScanner` accepts only a runtime-supplied,
pre-opened `O_RDONLY` regular-file descriptor. It duplicates the descriptor,
sets close-on-exec, acquires a nonblocking shared advisory lock and captures one
immutable file-size frontier. It never opens a path, changes an offset, writes,
truncates or repairs the archive.

Each `scanNext()` call performs bounded work: one metadata consistency check,
at most one exact 200-byte positional read and one canonical decode. Complete
records precede any partial tail. A partial tail is reported only when all prior
records have validated. Size change, short read, system error or decode failure
latches the scanner faulted at the current record index; no later record can be
silently skipped. Replacing or closing the descriptor is an explicit quiescent
supervisor operation. This scanner establishes physical and semantic record
validity only; cross-record identity and recovery-chain policy belong to the
next audit layer.

## Cross-record archive audit

`SignalQuarantineArchiveAudit` is allocation-free, syscall-free and independent
of the POSIX scanner. The supervisor starts it with the scanner generation,
captured complete-record count and trailing-byte count, then submits only
successfully decoded records with their physical indices. The audit requires
an exact generation and index progression, `archive_id == record_index + 1`, a
fully valid request/receipt pair and `durability_token == record_checksum | 1`.
This last equality prevents a structurally valid but unrelated durability claim
from entering the inspection summary.

Accepted records update a deterministic 64-bit rolling checksum over archive
identity, record checksum and recovery metadata. The final immutable summary
contains record count, first/last archive identity, quarantine sequence and
failed-session identity. Completion requires the exact captured record count
and no trailing bytes. Generation, index, identity or record rejection latches
the audit faulted; an early finish reports incomplete without discarding valid
progress. The component does not publish, replay, repair or delete signals.

Audit completion seals the full summary into a deterministic certificate
checksum. Validation covers scanner generation, expected and accepted counts,
first/last archive identities, quarantine and failed-session endpoints, rolling
content checksum, tail length and completion state. Empty and populated archive
shapes are distinct. A copied or partially reconstructed summary cannot be used
as an inspection capability without reproducing the complete valid shape.

After sequential audit, `inspectAt()` permits one bounded positional read while
the same scanner descriptor and generation remain active. It requires a valid
completed certificate whose record count and zero-tail shape exactly match the
scanner. The operation checks current file size, decodes the selected record and
requires `archive_id == index + 1`; it does not move the sequential cursor.
Contract rejection leaves the scanner usable. Any archive change, short read,
decode failure or identity mismatch latches it faulted. Indexed inspection still
does not authorize publication, transport or replay execution.

`SignalQuarantineReplayCandidateSelector` converts one certified inspected
record into an inert replay candidate. The candidate carries a monotonic local
selection sequence, scanner generation, audit-certificate checksum, physical
record index, archive identity, failed transport/session context, exact epoch
transition, record and request checksums, full frame fingerprint and all 104
wire bytes. Its independent checksum includes the complete frame, and canonical
wire decoding remains mandatory during validation.

Selection is allocation-free and rejects an invalid audit, generation mismatch,
out-of-range index, noncanonical archive identity or invalid record before
advancing its sequence. The selector deliberately owns no publisher, endpoint,
queue, descriptor or callback. A valid candidate is evidence for a later policy
decision, not authority to deliver the quarantined signal.

`SignalQuarantineReplayAuthorizationGate` is a single-supervisor state machine
restricted to `OfflineDeterministicValidation`. A sealed policy defines its
monotonic generation, nonzero identity and maximum authorization lifetime.
Issuance binds one monotonically increasing command id and authorization
sequence to the exact candidate checksum, audit certificate, scanner
generation, archive position, recovery epoch, target validation-run identity
and caller-supplied validity interval.

Only one authorization may be pending. Claim requires the exact candidate and
authorization, rejects pre-validity use and permanently consumes an expired
authorization. A successful claim returns a separately checksummed permit that
contains the exact wire frame. Repeated claim is rejected. The gate owns no
executor, publisher, signal queue or transport endpoint; the permit is an inert
capability value for a future offline replay runner and cannot reach the live
data-plane in this phase.

## Deterministic offline replay outcome

`runSignalQuarantineOfflineReplay()` is the only consumer of an offline permit
in this layer. It revalidates the policy, candidate, authorization and permit,
requires the caller's nonzero validation-run identity to match the sealed
authorization, then invokes the canonical wire decoder exactly once. The API is
a pure bounded operation: it owns no descriptor, publisher, publication queue,
transport endpoint, callback, clock, retry or wait primitive.

A successful decode emits an independently checksummed outcome that binds the
policy and run identities, authorization and candidate checksums, audit
certificate, physical archive position, failed/recovery epochs, frame
fingerprint and every decoded signal identity. Floating-point values are stored
as their exact IEEE-754 binary32 bit patterns, so two executions of the same
permit produce checksum-identical evidence. The archived source epoch is
reported separately from the recovery epoch; offline decoding does not
reinterpret or republish the historical record.

`SignalQuarantineOfflineReplaySession` places that pure operation behind a
single-supervisor, fixed-capacity validation session. Activation seals a
monotonic generation, session identity, target run and capacity of at most 64
entries. Accepted executions must advance authorization sequence, command id
and candidate sequence strictly; duplicate or reordered capabilities are
rejected before decode and do not alter the transcript.

Each accepted outcome appends one fixed-size entry whose checksum includes the
prior entry checksum (or the session-configuration checksum for the first
entry). The resulting chain makes removal, insertion and reordering visible.
Sealing a nonempty session emits a deterministic summary over its identity,
entry count, first/last authorization and candidate sequences, and terminal
chain checksum. Full, rejected and duplicate attempts leave accepted evidence
unchanged. Reactivation requires both a newer generation and a newer session
identity; no dynamic allocation, syscall or data-plane dependency is present.

The POSIX integration scenario exercises the complete offline evidence chain:
two distinct native publications and epochs are encoded, durably appended,
reopened read-only, scanned in physical order, cross-record audited, inspected
by certified index, selected as inert candidates, authorized once, decoded into
outcomes and sealed into a transcript. Running the complete read-side workflow
again with fresh control objects produces the same audit certificate, outcome
checksums, entry chain and transcript checksum. No Unix signal endpoint,
publication queue or live transport pump participates in this path.

## Offline supervisor command envelope

`SignalQuarantineOfflineReplayCommand` is a checksummed local control-plane
envelope with three explicit operations: Activate, ExecuteCertifiedRecord and
Seal. Every operation carries one monotonic command sequence plus supervisor,
policy, session and target-run identities. Activate alone may carry policy TTL
and transcript capacity; Execute alone may carry scanner generation, audit
certificate, record index and caller-provided issue/claim/expiry times; Seal
carries no execution authority.

Validation requires every field unused by the selected operation to be zero.
This canonical shape prevents an activation or seal request from smuggling an
archive position or validity interval, and prevents an execution request from
silently replacing active policy limits. The envelope contains no path,
descriptor, endpoint address, callback or wire-publishing destination. It is a
local command value only; monotonic admission and lifecycle effects are owned
by the supervisor layer.

`SignalQuarantineOfflineReplaySupervisor` is that single-owner lifecycle
boundary. Activation requires strictly newer supervisor, replay-policy and
session generations after a prior seal, and validates every command identity
against the supplied immutable policy and session configuration before any
state changes. Execute requires a strictly increasing command sequence, exact
active identities, a valid completed audit certificate, matching scanner
generation and archive position, a TTL within policy and remaining transcript
capacity before candidate selection or permit issuance occurs.

The supervisor then performs the only admitted sequence: select the certified
record, issue and claim one authorization, run the pure decoder and append one
transcript entry. Any impossible downstream disagreement after those preflights
latches the supervisor Faulted; ordinary malformed or stale inputs remain
retryable and do not advance command state. Seal is accepted only for a
nonempty transcript and exact active identities. The supervisor owns no file
descriptor, path, scanner, endpoint, publisher, queue or transport component.

`PosixSignalQuarantineOfflineReplayBridge` is the only adapter between a
read-only POSIX scanner and that supervisor. One call accepts one Execute
command, checks the certified audit against the scanner's immutable generation
and archive shape, performs at most one `inspectAt()`, then forwards the decoded
record to the supervisor. It contains no loop, retry, clock, descriptor
ownership, path selection or repair behavior; inspection and supervisor
failures remain distinct in its result and counters.

The command-driven integration scenario persists two signals with distinct
output epochs, constructs a completed audit through sequential scanning, then
executes two positional commands through the bridge and seals the supervisor.
Invalid command kind, audit checksum, scanner generation, certificate and index
are rejected without advancing the supervisor. Repeating the complete workflow
with fresh scanner, bridge and supervisor objects reproduces audit, outcome,
entry-chain and transcript checksums exactly.

The session coordinator constructs the archive request at the instant fault
recovery quarantines the frame, before transport generation can change. Its
archive transition accepts only the concrete POSIX sink, revalidates request,
frame and durable receipt, and asks the pump to release memory using that full
request/receipt pair. Any write, sync, receipt or release mismatch leaves the
quarantined bytes intact. Successful release is therefore downstream of durable
persistence and cannot occur from a bare fingerprint or caller assertion.
