# Deterministic usable beta release gate

## Scope and result

Version 0.10.81 is the deterministic usable beta of the single-machine,
logically separated Nasdaq TotalView-ITCH 5.0 over MoldUDP64 market-data book
reconstructor. The gate validates local correctness, deterministic replay,
sanitizer cleanliness, installation, and packaging. It does not certify the
software for direct production use or add matching-engine semantics.

The release evidence is:

- 131 of 131 tests pass in a portable Release build with native instruction
  selection disabled;
- all test targets, including the 1.5-million-order capacity stress test, keep
  assertions active in Release;
- 131 of 131 tests pass in a Debug build instrumented with AddressSanitizer and
  UndefinedBehaviorSanitizer;
- the canonical seven-event replay is stable across repeated Release runs and
  the sanitizer build;
- the pinned replay digest is
  `35fb86c0c9cc2e849d59dc079a5816d4361b6f293cc30b8c2426a270f8d96bdd`;
- the CMake install step and CPack package build complete successfully.

The sanitizer run found and the release fixes one failed-state defect: a
segmented reclamation writer-reopen failure could leave an ownership object
without a writer, while readiness inspection dereferenced the absent writer.
Readiness and writer access now represent that state without undefined
behavior. The gate also corrected a stale stress-test assumption: active-order
storage is deliberately bounded and preallocated, so the test now fills its
explicit 1.5-million-order capacity and proves deterministic rejection of the
next order.

## Reproduction

From the repository root, run:

```bash
./tools/run_deterministic_beta_gate.sh
```

An optional first argument selects the isolated gate directory. The
`LOB_BETA_GATE_JOBS` environment variable selects build parallelism. The script
does not write into the source tree and performs these steps:

1. configure and build portable Release;
2. run the complete Release CTest suite;
3. run the deterministic replay probe four times;
4. configure and build Debug with ASan and UBSan;
5. run the complete sanitizer CTest suite;
6. compare the sanitizer replay output byte-for-byte with Release;
7. install Release into the gate directory;
8. build the versioned CPack artifact.

On macOS, AddressSanitizer leak detection is disabled because the Apple runtime
does not provide supported LeakSanitizer operation. Address and undefined-
behavior checks remain active and fail fast. Linux runs enable leak detection.
Tests that exercise Unix, UDP, metrics, or raw networking require the host to
permit local socket operations.

## Remaining production gates

The beta result does not close these production-certification requirements:

- independently sourced Nasdaq fixtures and real-feed compatibility evidence;
- controlled Layer-2 raw-injection validation on supported interfaces;
- Linux x86-64 ASan/UBSan, TSan, sustained-load, soak, latency, and jitter runs
  on a declared reference machine;
- resource-exhaustion and network-fault campaigns outside deterministic local
  injection seams;
- real filesystem, reboot, and power-loss qualification on the intended
  storage stack;
- operational security hardening for future multi-machine control and data
  planes;
- Phase 8 active/standby high availability and any future matching product.

These are explicit post-beta roadmap items rather than hidden conditions of the
local deterministic milestone.
