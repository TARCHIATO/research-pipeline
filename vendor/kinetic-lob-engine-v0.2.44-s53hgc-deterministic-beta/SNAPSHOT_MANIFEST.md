# Kinetic LOB Engine - Current development manifest

Status: contract, bounded local SPSC IPC, control records, sequence
classification, snapshot double-buffer, fixed-capacity shadow oracle, circular
grid, scalar SPH density, provisional scalar PDE solver, integrated event
pipeline, Bid/Ask features, deterministic signal gates and vectorized density
benchmark foundation, fixed latency histogram, pipeline benchmark, sanitizer
configuration, fault-injection coverage, deterministic replay, independent
shadow differential oracle, portable replay framing, transactional
snapshot-seeded replay, canonical state-vector comparison and bounded consumer
IPC pump, versioned IPC ABI handshake and anonymous shared-memory
cross-process publication, consumer counters and opt-in latency instrumentation
validated; POSIX SHM lifecycle hardened against invalid names, zero sizes and
undersized objects; explicit CPU-affinity policy added without automatic
scheduling changes; named SHM tests remain skipped on the current host because
the SHM namespace is unavailable; latency acceptance gates and benchmark
decision output validated; deployment affinity matrices and bounded latency
campaign collection validated; conservative logical-CPU topology discovery and
multi-run latency aggregation validated; end-to-end publication/consumer
timestamp validation and anomaly rejection validated; signed clock-domain
offset calibration with median estimation and bounded jitter/offset gates
validated; calibrated clock offset applied to end-to-end latency observations
with overflow-safe timestamp transformation validated; fixed 128-byte clock
calibration profiles with checksum, expiry and contract matching validated.
bounded calibration traces with monotonic sample sequencing, deterministic
replay and trace checksums validated; calibration quality reports now reject
sequence gaps and timestamp regressions; trace-to-profile deployment gating
validated end to end.
versioned little-endian trace encoding with exact-size and payload checksum
validation validated.
transactional wire replay now rejects malformed payloads before profile
publication; the benchmark now executes the encoded, decoded and
deployment-gated calibration path. bounded host-clock reads now expose
platform capabilities and reject unsupported domains without fallback;
fixed-capacity trace collection now timestamps producer samples on the
consumer host with explicit rejection counters and no allocation; calibration
sessions now publish profile and wire trace transactionally, and a live host
probe validates the full acquisition path.
double-buffered profile publication now pins reader slots and advances a
monotonic generation, preventing profile tearing during live rotation;
bounded lease evaluation now distinguishes usable, refresh-due, missing,
expired, stale, regressed and invalid profiles.
profile publication and lease paths are sanitizer-clean and have a dedicated
bounded rotation benchmark.
end-to-end latency observation now consumes contract-matched leased profiles
and fails closed on missing, expired, stale or regressed calibration state.
the integrated consumer benchmark now rotates one profile generation per run,
refreshes outside the event hot path and records lease failures explicitly.
concurrent profile rotation and calibrated observation are validated together,
including fail-closed expiry during an active consumer lifecycle.
refresh scheduling now combines event count, elapsed time, expiry guard and
maximum profile age without consulting the publisher on every event.
the integrated benchmark now amortizes publisher reads at a 512-event cadence
while retaining per-event fail-closed expiry checks.
the complete clock-calibration control-plane boundary, ownership rules and
deployment gates are now documented and sanitizer-qualified.
the one-dimensional Wendland C2 kernel now has a validated fixed-capacity
stencil contract with explicit support and discrete-normalization diagnostics.
stencil density evaluation now provides transactional boundary renormalization,
mass conservation and first-moment diagnostics.
prepared conservative SoA evaluation now shares the scalar stencil contract
and validates field and diagnostic parity on adversarial edge-heavy grids.
quantitative parity gates now report cellwise absolute and relative errors,
L1/L2 norms, worst indices, mass drift and first-moment drift.
compact-support fallback evaluation and a three-path density benchmark now
quantify legacy, conservative scalar and prepared SoA performance.
the SPH numerical contract now freezes grid semantics, Wendland C2 support,
discrete normalization, conservative boundary handling, diagnostics, scalar
versus prepared-SoA parity budgets and fail-closed deployment gates.
the complete density path is Release, ASan/UBSan and TSan qualified on arm64;
native AVX-512 execution remains an explicit target-host qualification gate.
the integrated pipeline now selects legacy, conservative-reference or
conservative-prepared density explicitly and commits density/PDE state only
after configuration, stencil, evaluation and mass-budget validation.
the prepared density path now supports disabled, observational and enforcing
scalar differential-oracle policies with explicit cell, norm, mass and
first-moment parity results; enforcing violations preserve prior live state.
fixed-width saturating density counters now expose every terminal disposition,
oracle mode, parity failure, evaluated source and boundary correction together
with a bounded sequenced last-result record on the pipeline owner thread.
validated immutable density execution plans now bind configuration, prebuilt
stencil and nonzero generation identity so repeated production evaluations do
not reconstruct kernel weights.
density plans are now sealed values and an owner-thread activation boundary
rotates them transactionally, rejects invalid or non-increasing generations,
and fails closed when no plan is active.
an integrated density-plan benchmark now separates plan construction, direct
configuration, SoA preparation, kernel evaluation, active-plan execution and
oracle-enforced execution latency distributions.
the circular grid now carries a nonzero mutation revision and the pipeline
caches prepared conservative SoA state only for an exact plan-generation/grid-
revision pair; mutations and snapshot restores cannot consume stale cache data.
the complete transactional density pipeline, oracle, execution-plan rotation,
grid revision and cache ownership boundary is now documented and qualified
under Release, ASan/UBSan and TSan on the arm64 development host.
a bounded deterministic density scheduler now combines grid revision, event
count, elapsed time and minimum spacing without reading a clock internally;
evaluation acknowledgement requires the exact observed revision.
timestamped opt-in pipeline overloads now observe effective grid mutations,
reset scheduling on plan activation or snapshot restore, evaluate only when
due and retain pending work after any density rejection.
the bounded consumer pump now has an opt-in scheduled polling path that reuses
one caller-supplied timestamp for the batch and performs one post-batch density
decision, including on empty polls, while preserving the historical API.
the density scheduler now validates monotonic caller time, deduplicates repeated
regression reports, retains dirty grid revisions across time faults and rejects
timestamp-regressed plan activation or snapshot restore before state mutation.
a scheduled-consumer benchmark now separates historical empty polling, clean
and waiting scheduler checks, event-due batches and idle time-due evaluations.
observational scalar-oracle execution can now be sampled deterministically on
the first and every Nth valid candidate per plan generation; enforcing mode is
restricted to interval one and ephemeral sampled configurations fail closed.
the complete scheduled-density ownership, external monotonic-time contract,
batch polling semantics and sampled-oracle deployment gates are now documented
and qualified under Release, ASan/UBSan and TSan.
a unit-explicit, allocation-free PDE forcing model now maps committed density,
imbalance and normalized OFI into bounded velocity and non-conservative source
fields, with transactional publication and saturation diagnostics.
validated forcing configuration can now be sealed into a nonzero-generation
immutable execution plan with reciprocal scales and pressure normalization
precomputed outside the evaluation hot path; direct and planned paths are
bitwise-parity tested.
the integrated pipeline now owns monotonic forcing-plan activation, rejects
solver-grid spacing mismatches and executes forcing construction plus PDE step
against temporary state; forcing, density state and mass ledger commit together
only after complete success, while the historical explicit-forcing API remains.
the operator-split solver now fails closed on material negative states,
non-finite intermediate output and aggregate positivity-correction budget
breaches; accepted numerical corrections are explicit, and source, boundary
outflow, correction and state mass are integrated with the configured dx.
a standalone PDE acceptance gate now applies finite quantitative budgets to CFL,
integrated positivity correction, corrected-cell count and absolute-plus-relative
mass-balance residual, with an explicit terminal disposition for every failure.
each active forcing-plan generation now owns an immutable acceptance budget;
invalid budgets are rejected at activation and candidate state, forcing and
ledger remain unchanged when a solver-successful step fails the stricter gate.
a bounded deterministic PDE stepper now derives a conservative substep count
from the forcing velocity ceiling, viscosity and the stricter CFL threshold;
it rebuilds forcing per substep and transactionally validates both every local
step and the aggregated macro-step mass ledger.
the integrated pipeline now binds substep policy atomically with forcing plan
and acceptance budget, exposes a distinct bounded macro-step API, preserves all
legacy direct-step paths and records bounded attempts, completed work and every
terminal rejection class without publishing partial state.
a dedicated PDE runtime benchmark now separates direct one-step execution,
bounded one-, two- and four-substep macro execution and the substep-limit fast
rejection path; median cost scales approximately linearly with completed work.
the complete PDE runtime contract now freezes units, forcing equations,
operator splitting, positivity, integrated mass accounting, acceptance budgets,
bounded substepping, pipeline ownership, telemetry, deployment gates and known
model limitations; Release, ASan/UBSan and TSan qualification is complete.
a constant-work decayed OFI accumulator now uses caller-supplied monotonic time,
immutable nonzero-generation plans, exact exponential half-life semantics and
symmetric clipping; invalid deltas, stale plans and time regressions preserve
the previously committed value.
FeatureEngine now offers an opt-in timestamped stationary path while preserving
the historical cumulative API; depth and decayed OFI update transactionally,
idle snapshots decay the signal, plan rotation resets OFI without discarding
depth and snapshot metadata identifies generation, timestamp and mode.
KineticPipeline now owns OFI-plan activation and a unified external monotonic-
time boundary; timestamp regressions and missing timestamps are rejected before
sequence, shadow-book or grid mutation, so the same sequence remains retryable.
Snapshot restoration now seeds standing depth without manufacturing order flow,
preserves the active stationary plan on timestamped resynchronization and resets
OFI to zero at the restore timestamp. Feature lifecycle counters expose plan,
event, idle-decay and snapshot terminal outcomes on the owner thread.
a batched stationary-OFI microbenchmark now isolates exact decay cost from the
legacy and timestamped pipeline paths while holding live shadow-book cardinality
constant. On the unpinned arm64 development host, seven exploratory runs place
direct decay around 14-22 ns/event and median timestamped-pipeline overhead
around 35-49 ns/event; noisy tail results remain diagnostic, not deployment
acceptance evidence.
the stationary OFI contract now freezes units, sign convention, exact half-life
recurrence, clipping location, immutable plan lifecycle, pre-mutation time gate,
idle observation, snapshot-neutral flow semantics, telemetry, complexity and
target-host deployment requirements. Release, ASan/UBSan and targeted TSan
qualification covers the integrated runtime boundary.
a fixed-capacity multi-horizon OFI primitive now broadcasts one validated signed
flow increment across up to four strictly ordered half-lives. It shares one
timestamp frontier and generation, computes all candidates before commit,
reports per-horizon clipping as a bitmap and preserves all values on invalid
delta, stale activation, time regression or non-finite output.
FeatureEngine now publishes cumulative, stationary-single and stationary-multi
modes explicitly. The legacy scalar `ofi` remains the primary/fastest horizon,
fixed arrays expose all active horizons, and single-to-multi or multi-to-single
rotation requires one strictly increasing generation while retaining depth and
resetting flow state at the activation timestamp.
KineticPipeline now owns multi-horizon plan construction and activation under
the same external monotonic clock as density scheduling. Generic and
multi-specific saturating counters cover activation, while event retry,
timestamp-required mode and transactional snapshot restore operate unchanged
across single and multi stationary modes.
a fixed-cardinality scaling benchmark now isolates one through four horizon
costs in both the accumulator and complete event pipeline. Seven unpinned arm64
runs measured stable direct medians of 16, 19, 24 and 29 ns/event; typical
pipeline medians were 113, 114, 110-111 and 118-126 ns/event. The direct
four-minus-one increment is 13 ns; observed pipeline increment is typically
5-14 ns, while occasional p99 scheduler noise remains non-normative.
a standalone fail-closed OFI deployment gate now binds an immutable budget to
generation- and horizon-specific benchmark evidence. It rejects malformed
distributions, insufficient samples, unpinned execution, unqualified target
hosts, missing sanitizer qualification and each direct, pipeline or incremental
latency excess with a distinct terminal status.
qualified multi-horizon activation now evaluates evidence before plan mutation
and binds downstream readiness to the exact active generation. Snapshot restore
retains readiness, failed rotations preserve the qualified incumbent, and any
successful unqualified or single-horizon rotation revokes readiness immediately.
Qualification attempts, acceptances and rejections are saturating owner-thread
counters and do not add work to the event path.
a standalone allocation-free multi-horizon pressure projection now consumes
only deployment-ready stationary OFI snapshots from the exact qualified
generation. Immutable plans precompute reciprocal scales and normalized
weights; each horizon is smoothly bounded as x/(1+|x|), aggregated, and
optionally clipped to an explicit pressure ceiling. Invalid feature state,
mode, horizon cardinality, readiness or generation identity fails closed with
a distinct terminal status and no partial publication.
KineticPipeline now owns pressure-plan activation with monotonic generation
identity and exact binding to the currently qualified OFI generation. Any
successful OFI rotation revokes the prior pressure plan, while failed
activations preserve live state. Pressure evaluation fails closed during
resynchronization, records a bounded sequenced last result and exposes
saturating counters for every activation and projection terminal class.
a dedicated pressure benchmark now separates the allocation-free mathematical
projection from pipeline readiness checks, result recording and telemetry. On
seven unpinned arm64 runs, stable direct medians were about 10 ns/evaluation
and integrated medians about 31-32 ns/evaluation, implying roughly 21-22 ns of
pipeline ownership. Sporadic p999 scheduler spikes remain explicitly
non-normative and cannot serve as target-host deployment evidence.
a standalone pressure deployment gate now validates immutable acceptance
budgets against evidence bound to both pressure-plan and upstream OFI-plan
generations. It rejects malformed percentile ordering, horizon mismatch,
insufficient sampling, missing affinity, target-host or sanitizer qualification,
and every direct, integrated or ownership latency excess with distinct status.
qualified pressure activation now evaluates generation-bound deployment
evidence before any plan mutation and publishes downstream readiness only after
both evidence and activation succeed. Failed qualification preserves the live
qualified incumbent; successful OFI rotation revokes its pressure descendant;
snapshot restore retains a still-coherent qualification. A dedicated qualified
evaluation entry point fails closed when deployment readiness is absent.
an independent pressure-signal primitive now consumes only applied projections
from the exact qualified pressure generation. Immutable signal plans define
entry, exit and direct-flip thresholds plus a score gain; a bounded state
machine adds symmetric hysteresis across neutral, bid-dominant and ask-dominant
regimes. Sequence regression, resynchronization, non-finite output, missing
readiness and generation mismatch preserve the previously committed regime.
KineticPipeline now owns pressure-signal plan rotation and hysteresis state.
Activation requires the exact qualified pressure generation; successful
pressure rotation revokes the descendant signal while failed rotations preserve
it. Evaluations consume only the qualified pressure entry point and the last
actually applied kinetic sequence. Duplicate evaluation is rejected, and
snapshot restore retains the plan while atomically neutralizing signal state.
a three-way pressure-signal benchmark now separates the regime primitive,
timestamped event processing and complete qualified event-to-regime inference.
Across seven unpinned arm64 runs, warmed medians were about 24 ns for the signal
primitive, 115-118 ns for event processing and 230-235 ns end to end, yielding
roughly 112-120 ns of incremental qualified inference. Cold-run and tail
variation remain non-normative and require target-host qualification.
a standalone signal deployment gate now binds evidence to both signal and
qualified pressure generations. It validates direct, event-only and complete
inference percentile ordering, sample cardinality, owner-thread affinity,
target-host and sanitizer qualification, and emits a distinct terminal status
for every latency-budget violation.
qualified signal activation now evaluates deployment evidence before mutating
the active signal model and binds publishable readiness to the exact active
signal and qualified pressure generations. Failed qualification preserves the
incumbent; successful pressure rotation revokes its signal descendant; snapshot
restore retains readiness while neutralizing only hysteresis state. A separate
publishable evaluation entry point fails closed without accepted evidence.
a local fixed-width publishable signal record now occupies exactly 128 bytes,
is 64-byte aligned and trivially copyable, and carries monotonic publication and
kinetic sequences, the complete OFI/pressure/signal generation chain,
evaluation time, regime, score, confidence, pressure, validity flags and a
deterministic semantic checksum. Transactional publication rejects readiness,
generation, sequence, time and numeric faults before publisher state advances.
This local record is deliberately not yet declared a frozen IPC wire ABI.
KineticPipeline now owns that publisher and exposes one qualified signal-to-
record transaction with bounded terminal telemetry. A publication preflight
checks nonzero and monotonic kinetic sequence, caller-supplied evaluation time
and publication-sequence capacity before pressure projection or signal
hysteresis can mutate. Timestamp or sequence faults therefore leave the event
retryable; successful records bind the exact qualified OFI, pressure and signal
generations and advance publication state only after complete validation.
a dedicated signal-publication benchmark now separates direct 128-byte record
construction and checksum, rejected preflight, timestamped event processing and
the complete qualified event-to-record transaction. Across seven exploratory,
unpinned arm64 runs, warmed direct publication medians were about 95 ns, the
rejected preflight median was about 2 ns, and stable end-to-end medians were
about 466-470 ns versus 115-118 ns for event-only processing. The resulting
publication-path increment was about 349-353 ns; these host measurements remain
diagnostic and are not target-host deployment evidence.
a bounded local SPSC publication queue now validates record checksum, exact
publication continuity and strictly increasing kinetic sequence on both sides
of the handoff. Producer and consumer state occupy separate cache-line-aligned
regions, counters remain thread-owned, and the only shared fault state is
atomic. Queue exhaustion, corruption or sequence faults latch the boundary
invalid instead of silently dropping or overwriting records; recovery requires
an explicit quiescent producer-and-consumer reset while retaining lifetime
counters. A concurrent 10,000-record order test is clean under TSan.
KineticPipeline now exposes a bounded delivery transaction that checks sink
fault and capacity before pressure projection, signal hysteresis or publication
state can advance. Ordinary full-queue backpressure leaves the latest event
retryable after consumer drainage; a latched sink fault rejects immediately.
Successful delivery publishes and enqueues one exact record, while distinct
terminal telemetry separates backpressure, sink fault, publication rejection
and an unexpected post-publication enqueue failure.
a dedicated delivery benchmark now separates validated direct enqueue,
full-queue backpressure, event-to-publication and event-to-queue producer paths;
consumer drainage is performed outside timed regions. Across seven exploratory
unpinned arm64 runs, warmed medians were about 100 ns for direct enqueue, 41 ns
for backpressure, 470-472 ns for event-to-publication and 688-691 ns for
event-to-queue delivery. The queue boundary therefore added about 217-220 ns at
the median on this host; these results remain diagnostic rather than deployment
qualification evidence.
the local signal-output runtime contract now freezes owner roles, publication
preconditions, transaction order, SPSC memory ordering, backpressure, fault
latching, retry, telemetry and shutdown. Quiescent queue recovery now accepts a
validated continuity seed, and KineticPipeline seeds it from the publisher's
last committed publication and kinetic sequences. Invalid or exhausted seeds
preserve the faulted queue; successful recovery discards untrusted buffered
records, retains lifetime counters and resumes at the next exact publication.
The contract explicitly keeps this native boundary in-process because recovery
still requires a supervisor-coordinated downstream reset and no portable frame
or dedicated recovery control record exists.
local signal-record schema 2 now consumes eight reserved bytes for a nonzero
output epoch while preserving the exact 128-byte size and all prior hot-field
offsets. Epoch identity participates in the semantic checksum and is validated
independently by queue producer and consumer. Normal publication remains in one
epoch; pipeline-owned quiescent recovery seeds the queue with the next epoch and
advances the publisher before resumed publication. A recovered record therefore
exposes the discontinuity in-band while retaining globally monotonic publication
and kinetic sequences.
a downstream signal epoch gate now validates the record again and accepts exact
publication continuity only within one epoch. The first record in exactly the
next epoch is retained and reported as reset-required; no later record can pass
until the consumer acknowledges that exact epoch after resetting dependent
state. Epoch regression, skipped epochs, sequence faults or invalid payloads
latch the gate faulted. Quiescent snapshot seeding supports controlled consumer
attachment without relaxing live-path continuity.
a bounded signal-output consumer now composes queue pop and epoch gating behind
one terminal-status API. It checks a faulted or reset-pending gate before
touching the queue, retains the first record of a new epoch exactly once, and
prevents a second pop until the dependent-state reset is acknowledged for that
exact epoch. Queue faults, queue rejections, epoch rejections and acknowledgement
failures remain distinct; owner-thread counters cover every disposition and
quiescent seeding preserves the same fail-closed transition semantics.
a dedicated output-consumer benchmark now preloads outside timed regions and
separates validated queue pop, integrated acceptance, empty polling, first epoch
transition, reset-pending rejection and exact acknowledgement. Seven exploratory
unpinned arm64 runs measured direct-pop medians of 108 ns, integrated acceptance
of 221-273 ns, empty polling at 22 ns, transition retention at 291-292 ns,
pending rejection at 11 ns and acknowledgement at 20 ns. The observed bimodal
integrated cost remains diagnostic and cannot qualify a target deployment.
portable signal-output wire version 1 now maps one verified native record to an
exact 104-byte little-endian frame without carrying native padding, alignment,
checksum or reserved storage. Integer widths, IEEE-754 binary32 bit patterns,
header and payload sizes, schema identity, flags, reserved bytes and an FNV-1a
payload checksum are explicit. Both directions stage their output and commit
only after full validation; decode reconstructs the native semantic checksum
and invokes the canonical record verifier. Framing remains downstream of the
local SPSC consumer and adds no producer-hot-path work.
a bounded wire adapter now composes native consumer polling, version-1 encoding
and a dedicated SPSC frame queue. If the wire queue is full, exactly one encoded
frame is retained and retried before any later native input can be popped;
backpressure therefore causes neither drop nor reorder. Reset-required remains
out of band until exact acknowledgement, after which the retained transition
record follows the same delivery rule. Producer and wire-consumer counters are
cache-line separated, quiescent recovery is explicit, and a concurrent 10,000-
record ordered transfer is clean under TSan.
a dedicated wire benchmark now isolates direct encode, direct decode, integrated
forwarding, wire pop, full-queue retry and concurrent transfer plus decode. Seven
exploratory unpinned arm64 runs measured stable medians of 204-212 ns encode,
303 ns decode, 510-511 ns integrated forward, 3 ns wire pop, 10 ns saturated
retry and 686-724 ns per record for 100,000-record concurrent transfer. Tail
variation remains non-normative and requires target-host affinity qualification.
a transport-neutral downstream pump now binds an opaque endpoint through fixed
noexcept start, all-or-none send, stop and recovery callbacks. Its explicit
unconfigured, stopped, running, draining and faulted lifecycle retains exactly
one frame across backpressure, closure and faults, and forbids later wire pops
until that frame transfers. Clean drain requires upstream quiescence and calls
endpoint stop only after pending and queued frames are empty. No socket, system
call, allocation, lock, clock read or mutable control API enters the core.
a dedicated transport-pump benchmark now isolates direct callback dispatch,
successful wire-pop/send, empty polling, retained backpressure, closed-endpoint
restart plus retry and drain completion. Seven exploratory unpinned arm64 runs
measured stable medians of 1 ns direct callback, 18 ns complete pump send,
5-6 ns empty poll, 3-5 ns retained backpressure, 9-10 ns restart plus retry and
6-9 ns drain completion. These values exclude every real transport cost.
a concrete connected Unix-datagram endpoint now implements the frozen transport
pump callbacks without moving address, path, identity or authorization policy
into the mathematical engine. The runtime supplies a pre-connected descriptor;
the endpoint transactionally duplicates and validates AF_UNIX/SOCK_DGRAM,
enforces non-blocking and close-on-exec flags, suppresses SIGPIPE where the host
supports it, and sends exactly one complete 104-byte frame or none. Retryable
kernel pressure, peer closure and hard transport faults remain distinct. A
retained pump frame survives peer closure and is retried before any later frame
after quiescent descriptor replacement. Descriptor generation prevents recovery
of a hard fault against the same failed transport instance.
a concrete Unix-datagram benchmark now separates endpoint send, wire-pop plus
pump send, receive, receive plus complete decode, saturated retry and quiescent
descriptor replacement plus retained-frame delivery. Across seven exploratory
unpinned arm64 runs, warmed medians were 570-591 ns for endpoint send, 593-632 ns
for pump send, 614-638 ns for receive, 971-1000 ns for receive plus decode,
567-583 ns for saturated retry and 4.50-4.75 us for descriptor replacement,
pump restart, retained retry and receive. Socket creation and failed-peer
detection are excluded from the replacement sample. These host values remain
diagnostic and cannot qualify the target deployment.
a bounded Unix-datagram receiver now duplicates only a runtime-supplied,
pre-connected descriptor and performs at most one nonblocking receive per poll.
It rejects every datagram whose size is not exactly 104 bytes, then requires
complete wire and native-record validation before applying output-epoch,
publication-sequence and kinetic-sequence continuity. The first record in the
next exact epoch is retained by the continuity gate; while reset is pending no
later datagram is consumed. Decode failures do not advance continuity, whereas
sequence or epoch violations latch the receiver fail-closed. Transport
replacement and continuity reseeding remain distinct quiescent operations, and
all terminal dispositions have lifetime telemetry.
the receiver now negotiates kernel-drop visibility explicitly. On hosts and
sockets accepting `SO_RXQ_OVFL`, `recvmsg` consumes the cumulative 32-bit drop
counter, handles one counter wrap between observations, accumulates a saturating
64-bit lifetime total and stops fail-closed before decoding the delivered
datagram when any loss is reported. Proven overflow can be cleared only by a
valid quiescent continuity seed; descriptor replacement alone is insufficient.
Unsupported hosts expose an unavailable capability instead of falsely
reporting zero loss. The portable counter arithmetic is fully tested here; the
conditional ancillary-data path remains a Linux target-host qualification gate.
a supervisor-driven three-message session handshake now binds a nonzero,
monotonic session identity to the exact transport generation, wire version,
native schema, output epoch and continuity frontier. Receiver Ack binds the
semantic Offer checksum and sender Commit binds the Ack checksum. Both peers
fail closed on malformed, replayed, mismatched or out-of-state peer messages.
The receiver activates only after Commit validation; the sender remains in an
explicit commit-prepared state until the supervisor confirms Commit delivery.
Clean stop and fault recovery retain the activated-session high-water mark.
These native control structures are deliberately not a portable wire ABI.
a portable control codec now serializes Offer, Ack and Commit into exact
64-byte little-endian frames with a 16-byte common header and 48-byte typed
payload. Header magic, protocol version, message type, zero flags, exact sizes,
FNV-1a payload checksum, message semantic checksum, contract versions and every
reserved byte are validated before destination commit. The transport checksum
and semantic binding checksum remain distinct, and no native padding,
alignment or endianness enters the frame.
a session-bound Unix-datagram runtime gate now permits data-plane activation
only after the three-message handshake reaches Active and only when the live
descriptor generation exactly matches the generation carried by the Offer.
Receiver activation transactionally seeds output epoch, publication sequence
and kinetic sequence from the negotiated frontier before polling can begin;
sender activation starts the transport pump only after the endpoint generation
is verified. The receiver must be bound before the sender, closing the window in
which data could be emitted before continuity is ready. A real connected-socket
integration test proves first-record delivery through publication queue, wire
adapter, transport pump, Unix datagram, decode and receiver continuity checks.
a single-supervisor Unix-datagram coordinator now owns activation order, bounded
drain progression, receiver shutdown, session invalidation and quiescent
transport replacement. Each stop advance processes at most one retained or
queued frame. Replacement installs both descriptors at one explicit generation
strictly greater than either prior component generation. Partial installation
closes both sides and latches the coordinator faulted; retry jumps both sides to
a new common generation, preventing permanent identity divergence. Retained
frames reject replacement rather than crossing a session boundary silently.
fault-path recovery now preserves an uncertain retained frame in a dedicated,
non-overwritable quarantine slot instead of deleting it or replaying it across a
session boundary. Authorization requires the exact successor of the failed
session's output epoch. The next activation requires both a newer session
identity and an Offer carrying that authorized epoch; stale-epoch handshakes end
before either data-plane component starts. The integration scenario also
resynchronizes publisher, publication queue and wire adapter to the explicit
frontier, then proves clean delivery while the quarantined frame remains fully
decodable for audit or replay.
a local archive-proof contract now binds the complete quarantined wire-frame
fingerprint to quarantine sequence, failed session, transport generation and
failed/recovery epochs. A corresponding receipt binds exact committed bytes,
archive identity and a nonzero durability token back to the request checksum.
Mutation tests cover frame bytes, continuity metadata, byte count, identities,
durability token and both checksums. This layer deliberately defines no callback,
path, network destination or retention release, so signal bytes cannot leave the
process or be erased before a concrete sink is explicitly authorized.
a synchronous POSIX archive sink now accepts only an exclusively locked,
runtime-supplied append-only regular-file descriptor. It emits exact 200-byte
little-endian records containing a 96-byte metadata envelope and complete
104-byte signal frame. Short writes and sync failures latch the sink faulted and
produce no receipt. A durability receipt is constructed only after `fdatasync`
on Linux or the stronger `F_FULLFSYNC` on macOS. Path selection, permissions and
retention policy remain outside the Kinetic engine.
the Unix-datagram session coordinator now captures an immutable archive request
at quarantine time, before any transport-generation replacement can alter the
recovery context. Quiescent release accepts only a receipt produced by the
concrete POSIX archive and validates every request field, frame fingerprint,
committed byte count, archive identity, durability token and binding checksum
against the exact retained frame. The pump clears quarantine memory only after
that complete proof succeeds; archive, receipt or release rejection leaves the
frame intact. Integration coverage proves the ordered durable append, receipt,
release, epoch recovery and first post-recovery delivery sequence.
a transport-independent canonical archive-record codec now owns the exact
200-byte format previously private to the POSIX writer. Transactional encoding
and decoding validate magic, version, fixed lengths, reserved bytes, archive
identity, record checksum, archive request and reconstructed receipt. Decode
also invokes the canonical signal-wire decoder, rejecting a checksummed record
whose embedded signal is semantically invalid. The POSIX sink now uses this
single codec, eliminating writer/reader layout drift before scanner work begins.
a bounded POSIX archive scanner now accepts only a runtime-supplied read-only
regular-file descriptor, duplicates it with close-on-exec, obtains a shared
nonblocking lock and freezes one byte-size frontier. Each call performs one
metadata check, at most one positional record read and one canonical decode.
Complete records are exposed before a partial tail; archive growth or shrinkage,
short reads and decode failures latch the exact current index faulted. The
scanner never opens a path, mutates an offset, repairs bytes or skips a rejected
record, and lifetime counters expose every terminal disposition.
an allocation- and syscall-free cross-record audit now binds one scanner
generation, captured record count and tail length to an exact observation
sequence. It enforces physical index progression, archive identity equal to
index plus one, complete request/receipt validity and durability-token binding
to the record checksum. Accepted metadata feeds a deterministic rolling digest
and first/last identity summary. Completion requires every captured record and
zero tail bytes; an early finish remains retryable, while identity, generation,
record or tail violations latch the audit faulted without replay side effects.
completed audit summaries now carry a deterministic certificate checksum over
their scanner generation, archive shape, endpoint identities, rolling digest,
tail length and completion state. Indexed inspection accepts only a valid
certificate matching the still-open scanner generation and exact zero-tail
archive shape. One positional read revalidates the selected canonical record
and physical archive identity without moving the sequential cursor. Contract
rejections preserve scanner usability; file, read, decode or identity faults
latch fail-closed, and no inspection path can publish or transmit a signal.
a bounded replay-candidate selector now converts one certified indexed record
into an inert, independently checksummed value. It binds a monotonic selection
sequence, scanner generation, audit certificate, physical index, archive and
failed-session identities, transport generation, exact epoch transition,
request and record checksums, frame fingerprint and every signal-wire byte.
Invalid audit, generation, index, identity or record input cannot advance the
selection sequence. The selector owns no descriptor, publisher, queue,
endpoint or callback, so candidate construction grants no delivery authority.
a local single-supervisor authorization gate now restricts replay permits to
offline deterministic validation. Immutable policies bind monotonic generation,
identity and maximum TTL. Each authorization binds one monotonic command and
authorization sequence to the exact candidate, audit, archive position,
recovery epoch, target validation run and caller time window. Only one token may
be pending; successful or expired claim consumes it, and duplicate claim fails.
The resulting permit is independently checksummed but remains inert: the gate
owns no executor, publisher, queue, descriptor or transport endpoint.
a pure bounded offline runner now consumes the exact policy, candidate,
authorization and permit tuple for one explicitly named deterministic
validation run. It invokes only the canonical wire decoder and emits a sealed
outcome binding archive evidence, epoch transition, signal identities and exact
IEEE-754 value bits. Repeated evaluation of the same immutable inputs yields the
same outcome checksum. The runner has no publisher, queue, transport,
descriptor, callback, clock, retry or live data-plane access.
a fixed-capacity offline replay session now chains up to 64 accepted outcome
proofs without allocation. Session generation and identity are monotonic;
authorization sequence, command id and candidate sequence must each advance
strictly. Duplicate, reordered, invalid and over-capacity executions cannot
change accepted transcript state. Sealing emits a checksummed summary bound to
the configuration, first/last capabilities and terminal checksum chain.
the complete POSIX archive-to-transcript workflow is now covered end to end.
Two signal records with distinct publication and output-epoch identities are
durably appended, scanned, audited, inspected, selected, authorized, decoded
and sealed. A fresh second read-side run reproduces the audit, outcome, chain
and transcript checksums exactly, while the scenario includes no live endpoint,
publication queue or transport pump.
a canonical offline supervisor command envelope now distinguishes activation,
certified-record execution and sealing. Every command binds supervisor, policy,
session and target-run identities plus a monotonic command sequence. Strict
operation-specific zeroing prevents authority from leaking between command
kinds; no command can carry a path, descriptor, callback, endpoint or live
publication destination.
a single-owner offline replay supervisor now validates monotonic command,
supervisor, policy and session identities before orchestrating candidate
selection, one-shot authorization, pure decode and transcript append. Audit,
archive index, TTL and capacity checks precede permit consumption. Unexpected
post-preflight disagreement latches Faulted, while malformed or stale external
input leaves command state retryable. The supervisor owns no descriptor,
scanner, path, endpoint, publisher, queue or transport.
a narrow POSIX offline bridge now verifies one Execute command against the
scanner's immutable generation and certified archive shape, performs at most
one positional inspection and forwards exactly one record to the supervisor.
It owns no descriptor, path, clock, retry loop or repair action. End-to-end
coverage proves that invalid command, audit, generation, certificate and index
inputs cannot advance supervisor state, and that a fresh rerun reproduces every
audit, outcome, chain and transcript checksum.
a portable little-endian offline transcript codec now serializes a sealed
session into a bounded 112-byte header plus at most 64 fixed 72-byte entries.
The wire checksum covers every meaningful header and payload byte. Decoding is
transactional and independently reconstructs the session configuration,
checks every entry checksum and strict sequence, verifies the checksum chain,
and binds the first, last and terminal evidence back to the sealed summary.
a one-shot POSIX transcript archive now accepts only an independently decoded
portable transcript and an empty append-only regular file supplied by the
runtime. It duplicates the descriptor with close-on-exec, takes a non-blocking
exclusive advisory lock, performs one bounded write followed by full durable
synchronization, and returns a checksummed receipt binding file generation,
session identities, summary checksum, wire checksum and committed byte count.
Invalid or duplicate requests cannot append bytes; write or sync ambiguity
latches the sink faulted. The component owns no path or retry policy.
a bounded read-only POSIX verifier now captures one immutable regular-file
shape, performs one positional read, transactionally decodes the transcript
and binds its identities and checksums to the durable receipt. Receipt mismatch
is retryable input rejection; archive mutation, I/O ambiguity or corruption
latches verification faulted. End-to-end coverage proves identical fresh-run
wire bytes, durable persistence, independent verification and fail-closed
corruption detection. This closes the deterministic Beta evidence chain.

This snapshot contains only the Kinetic LOB repository. It does not contain
the LOB engine, build directories, runtime artifacts, or Git metadata.

- Phase: 53-HG-C - deterministic Beta qualification and transcript verification
- Version: 0.2.44-s53hgc-deterministic-beta
- Source directory: `<original-local-source>`
- Build directory: `/private/tmp/kinetic-lob-build-0244`
- Validation: Release build successful; complete campaign passed 104/104
  tests; no compiler warnings; strict clang-format check passed; fresh-run
  reproducibility, exact portable persistence, independent receipt-bound read,
  mismatch rejection and corruption fault latching passed under ASan/UBSan and
  TSan.
- C++ source LOC: 29814 across include, src and tests; the signal-output, wire,
  transport, receiver and session contracts contain 1240 documentation lines
- Beta status: deterministic Beta exploitable is complete and GO for replay,
  shadow integration, research validation and latency characterization
- Next gate: begin post-Beta production hardening with final IPC ABI freeze,
  target-host qualification and sustained venue-shaped overload campaigns
- Known provisional decisions: 128-byte local schema-2 record; no final IPC
  freeze; no ML
