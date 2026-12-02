# Deterministic Beta Qualification

## Decision

Version `0.2.44-s53hgc-deterministic-beta` is a **GO for deterministic Beta
evaluation**.

This decision means that the bounded, non-ML Kinetic LOB path can be integrated
and evaluated against certified input streams without modifying the ingestion
LOB engine. It does not authorize unattended production trading or remove the
remaining host-specific deployment gates.

## Qualified scope

The deterministic Beta includes:

- schema-2 canonical input validation and sequence-quality handling;
- bounded SPSC and POSIX shared-memory ingestion boundaries;
- snapshot reconstruction and deterministic recovery behavior;
- scalar and SIMD SPH density evaluation with parity diagnostics;
- bounded PDE forcing, stepping, acceptance and fail-closed status propagation;
- stationary and multi-horizon OFI and pressure features;
- deterministic signal qualification, publication and epoch control;
- bounded wire encoding, local transport sessions and receiver continuity;
- quarantine archive, audit, positional inspection and replay authorization;
- command-driven offline replay with fixed-capacity checksummed transcripts;
- portable transcript encoding, durable one-shot POSIX persistence and
  independent read-only verification.

The ingestion LOB remains an external producer. Kinetic LOB consumes its
contract and never owns or mutates ingestion state.

## Determinism evidence

The certified offline path is:

1. append signal records to a durable quarantine archive;
2. scan and audit the immutable archive shape;
3. select records by certified position;
4. issue and consume bounded one-shot replay capabilities;
5. decode and execute without a live publisher, queue or endpoint;
6. chain accepted outcomes into a fixed-capacity session transcript;
7. seal and encode that transcript in a portable little-endian frame;
8. durably persist exactly one frame to a runtime-supplied file descriptor;
9. reopen it read-only and independently verify the receipt, all semantic
   invariants, entry checksums and checksum chain.

A fresh second execution over the same archive reproduces the audit
certificate, outcome checksums, transcript chain, summary checksum, wire bytes
and wire checksum. Corruption, truncation, stale identity, sequence regression,
receipt mismatch and archive-shape changes fail closed.

## Operational boundaries

The following remain outside this Beta:

- no mutation of the external ingestion LOB engine;
- no remote mutative control plane;
- no FNO, DeepONet or other learned operator in the decision path;
- no claim that the provisional 128-byte local schema is the final IPC ABI;
- no production latency commitment for AVX-512 on an unqualified host;
- no production authorization before CPU isolation, clock calibration,
  transport sizing and venue-specific acceptance campaigns pass;
- no guarantee of profitability or model validity from software determinism.

The Beta is therefore suitable for deterministic replay, shadow operation,
research validation, integration testing and latency characterization. It is
not yet a production release.

## Required checks for each Beta build

Every promoted Beta snapshot must satisfy:

- warning-clean Release build;
- complete CTest campaign;
- targeted ASan/UBSan and TSan coverage for changed ownership boundaries;
- strict `clang-format` verification for changed C++ files;
- no Git metadata, build directory or runtime artifact in the snapshot;
- exact source-copy verification;
- no write to the ingestion LOB repository.

## Exit criteria toward a release candidate

A release-candidate decision additionally requires:

1. freeze and version the production IPC ABI with the ingestion producer;
2. qualify all target CPU models, SIMD paths and affinity profiles;
3. run sustained venue-shaped replay and overload campaigns;
4. define deployment configuration ownership and rollback procedures;
5. complete observability, alert thresholds and incident runbooks;
6. validate numerical and signal acceptance thresholds on held-out data;
7. keep any future neural operator observational until it passes deterministic
   parity, bounded-latency and rollback gates.

