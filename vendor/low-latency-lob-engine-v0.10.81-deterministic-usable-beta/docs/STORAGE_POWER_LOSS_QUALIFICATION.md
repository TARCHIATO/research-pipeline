# Storage power-loss qualification

## Scope

Version 0.9.21 adds a non-destructive foundation for target-device power-loss
experiments. The `lob-storage-qualify` build target can prepare a durable record
from an isolated segmented topology and verify that record after a reboot.

It cannot execute reclamation, unlink a segment, suspend a production process,
or cut power. It is not installed by the package and is not connected to
`lob-live`, `lob-replay`, configuration, control APIs, or runtime lifecycle.

## Safety boundary

Always work on an offline experiment copy on the exact filesystem, mount,
controller, and storage device being qualified. Never point this tool at a
running or production topology. `prepare` acquires the normal topology guard and
fails if another owner is active.

The only write performed by the tool is creation of the explicitly supplied
record path with `O_EXCL`. Existing files and symbolic links are never
overwritten. The record file and parent directory are synchronized before
success is reported. `verify` performs no writes.

The repository intentionally provides no generic `arm` command. A command that
accepted arbitrary paths and unlinked a journal segment would be too easy to
misuse. Any future device-specific arming harness requires separate explicit
authorization and review.

## Qualification record

The fixed 168-byte version-1 record contains:

- the requested `after-unlink` or `after-directory-sync` boundary;
- oldest reclaimable segment ID and observed size;
- reconstructed journal sequence and complete state digest;
- a SHA-256 binding of normalized snapshot, catalog, manifest, and journal-base
  paths;
- the current operating-system boot identity; and
- a SHA-256 checksum over the complete record prefix.

Linux uses `/proc/sys/kernel/random/boot_id`. macOS uses `kern.boottime`, with a
boot-created system marker as a sandbox-compatible fallback. Unsupported boot
identity sources fail closed.

Create a record only after the isolated topology and intended candidate have
been reviewed:

```sh
./build/release/lob-storage-qualify prepare experiment.pwr after-unlink \
  isolated.snapshot isolated.catalog isolated.manifest isolated-journal
```

Reusing a record path fails because records are immutable experiment evidence.

## External experiment

An independently reviewed hardware harness must stop at exactly one executor
boundary and cause a real host or device power interruption, not merely process
termination or an orderly reboot.

Expected candidate outcomes are:

| Boundary | Valid outcome after reboot |
| --- | --- |
| immediately after successful `unlink`, before directory sync | present or absent |
| after successful parent-directory `fsync` and close | absent only |

In both cases, the exact primary authority must reconstruct to the sequence and
state digest stored before the experiment.

## Post-reboot verification

After power restoration, mount the same filesystem with the same relevant
options and run:

```sh
./build/release/lob-storage-qualify verify experiment.pwr \
  isolated.snapshot isolated.catalog isolated.manifest isolated-journal
```

Verification rejects malformed/checksum-invalid records, different normalized
paths, same-boot execution, failed authority reconstruction, changed sequence or
state digest, unsafe candidate artifacts, and a present candidate after the
directory-sync boundary.

A different boot identity proves only that a reboot occurred. The laboratory
procedure must independently record that the reboot resulted from the intended
abrupt power interruption.

## Automated evidence

CI tests prove record creation, immutability, fixed size, checksum rejection,
same-boot anti-replay, and exact process suspension at the unlink and
directory-sync boundaries. Suspension and forced process death operate only on
temporary test fixtures; they are logical protocol evidence, not physical
storage certification.

## Remaining gate

No target filesystem/device is certified by version 0.9.21. Physical evidence
must be collected on every supported deployment storage class before runtime
reclamation can be considered. Deployment policy values, lifecycle integration,
observability, and operator controls also remain separate gates.
