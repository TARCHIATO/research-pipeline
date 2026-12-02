# Deterministic usable beta exit criteria

The beta milestone applies to the single-machine market-data reconstructor with
logical process separation. It does not claim Nasdaq certification, reference-
Linux performance certification, high availability, or matching-engine scope.

The milestone is reached only when all of the following are true:

1. Nasdaq ITCH 5.0 and MoldUDP64 inputs pass the complete local conformance,
   malformed-input, sequence, session, and deterministic simulator suites.
2. Equivalent accepted event history produces equivalent complete state and
   digest through replay, restart, and supported compiler optimization modes.
3. Gaps, recovery failure, session replacement, capacity exhaustion, and
   downstream loss fail closed without publishing compromised state as valid.
4. Portable snapshot, journal, manifest, segmented authority, and delivery
   chain restart paths select one explicit authority or refuse startup.
5. The interpretation client can bootstrap, recover, migrate, rotate within an
   epoch, transition epochs, and resume output through public runtime paths.
6. Crash and returned-I/O campaigns cover those client startup and rotation
   compositions, including old-or-new authority proof after every commit seam.
7. Configuration, lifecycle events, readiness, exit codes, and Prometheus
   evidence are sufficient to diagnose every fail-closed runtime outcome.
8. Release, sanitizer, and deterministic replay suites pass without known local
   correctness defects; beta artifacts and operating instructions are current.

External production gates remain mandatory after beta: independently sourced
Nasdaq fixtures, controlled raw Layer-2 validation, Linux x86-64 sanitizer and
performance runs, sustained-load and soak evidence, and real storage/reboot or
power-loss qualification. Phase 8 high availability is also post-beta.

Version 0.10.81 satisfies all eight local criteria. The accumulated gate passes
131 Release tests and the same 131 tests under ASan/UBSan, verifies a pinned
cross-build replay digest, installs the public artifacts, and builds the
versioned package. The exact procedure and remaining external gates are
recorded in `DETERMINISTIC_BETA_RELEASE_GATE.md`.
