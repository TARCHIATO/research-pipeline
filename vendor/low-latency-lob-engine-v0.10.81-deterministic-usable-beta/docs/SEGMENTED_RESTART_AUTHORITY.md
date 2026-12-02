# Segmented restart authority

## Scope

Version 0.9.7 adds an isolated retained-candidate authority for segmented
restart. It does not alter runtime configuration, acquire a live writer, rotate
segments, publish a catalog or manifest, or delete retained artifacts.

The caller supplies three independently ordered path lists:

- persistence manifests;
- complete snapshot format-3 artifacts;
- journal segment catalogs.

Primary-first ordering is conventional, but ordering is caller policy. A path
has no authority merely because it appears earlier.

## Bounded selection

Each list must contain between one and 65 entries. Empty paths and artifacts
that fail decoding or bounded inspection are ignored. The selector:

1. inspects each snapshot once using a 64 KiB streaming digest buffer;
2. restores each catalog identity once under catalog limits;
3. restores manifests in caller order;
4. finds the first catalog whose complete identity is authorized by that
   manifest;
5. finds the first snapshot whose sequence, source, and complete artifact
   digest exactly match that manifest;
6. attempts transactional segmented restart for that coherent triplet.

At most one triplet is attempted per usable manifest, so the number of full
LOB reconstructions is bounded by 65 rather than by the Cartesian product of
all candidate lists. A failed higher-priority coherent triplet may fall back to
a later retained manifest; the first successful restart wins.

## Snapshot inspection boundary

`CompleteSnapshotFile::inspect_identity` validates the fixed header, declared
file size, configured maximum size, and SHA-256 over the canonical header prefix
and complete payload. It does not decode records or construct engine state.

Inspection is only a candidate filter. `TransactionalRestart` subsequently
reopens the selected path, performs the full structural restore, and verifies
the same manifest binding. Replacement or mutation between inspection and full
restore therefore causes explicit failure rather than authorizing different
bytes.

## Result policy

The authority reports:

- `Restored` only with a successful transactional restart and all selected
  paths;
- `ConfigurationInvalid` for empty, excessive, or unusable caller limits;
- `NoUsableManifest` when no segmented manifest candidate decodes;
- `NoCoherentArtifactSet` when no exact manifest/snapshot/catalog join exists;
- `RestartFailed` when coherent authority existed but every attempted private
  reconstruction failed.

No partially reconstructed state is returned. On total restart failure, the
diagnostic from the highest-priority coherent triplet is retained while the
attempt count records all bounded fallback attempts.

## Remaining activation gates

Portable runtime startup does not consume this selector in version 0.9.7.
Exclusive writer handoff, active-segment sealing, crash-safe catalog/manifest
publication ordering, retention deletion, and rotation failure campaigns remain
required before non-zero journal rotation is operationally valid.

Version 0.9.8 composes the selector with a topology guard and active-writer
acquisition as another isolated boundary. Production committer integration,
sealing, publication ordering, and retention remain open.

Versions 0.9.9 through 0.9.11 add the accepted-event committer, fail-closed
rotation preparation, and snapshot/catalog-first manifest-last authority
publication. Portable runtime adoption, composed failure campaigns, and
retention deletion remain open.

Versions 0.9.12 through 0.9.16 complete rotation and compaction logical failure
evidence, guard temporary/orphan cleanup, prune excess retained backups only
after a full primary restart proof, and publish a checkpoint-rooted compact
catalog. Portable runtime adoption, journal-segment reclamation, and physical
power-loss evidence remain open.
