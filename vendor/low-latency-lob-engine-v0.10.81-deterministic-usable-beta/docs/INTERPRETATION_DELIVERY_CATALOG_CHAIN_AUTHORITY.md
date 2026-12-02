# Interpretation Delivery Catalog Chain Authority

## Scope

Version 0.10.64 adds read-only selection of a complete chained delivery
authority. It restores only explicitly named primary artifacts and performs no
repair, publication, migration, or backup promotion.

## Deterministic catalog paths

Catalog artifacts are addressed from a configured catalog base path as:

```text
<catalog-base>.epoch.<12-digit-epoch>.generation.<20-digit-generation>
```

Version 0.10.65 adds the generation qualification after transaction design
proved that an epoch-only path would require in-place replacement of the
active catalog during sealing. Generation-qualified paths make catalogs
copy-on-write: the old active catalog and the proposed sealed replacement can
coexist until the chain's atomic authority switch. The accepted epoch index is
bounded at `999999999999`, and generation zero is rejected.

The chain primary path, catalog base path, and segment base path are distinct
inputs. Empty and embedded-null paths fail before filesystem access.

## Selection protocol

Selection performs these ordered read-only checks:

1. restore and self-verify the named primary chain;
2. restore exactly the epoch catalogs required by that chain;
3. recompute and verify the complete catalog artifact graph;
4. exactly scan and verify every segment in every sealed epoch; and
5. delegate the active epoch to the existing append-only primary selector.

The active selector requires every sealed segment to match exactly. Its final
active segment may contain a verified append-only suffix beyond the catalog
descriptor, preserving the existing restart contract for writes completed
after the most recent catalog publication.

## Backup posture

Retained chain and catalog backups are never candidates for implicit
selection. A missing or corrupt primary fails closed even when a valid backup
exists. Choosing a predecessor after writes may have resumed in a successor
would require a higher-level transaction record and cannot be inferred safely
from filenames or generations.

## Activation boundary

The selector is not wired into runtime startup in version 0.10.64. The next
required layer is an exclusive epoch-seal transaction that creates the next
catalog, publishes the chain, and proves restart behavior at every
multi-artifact crash boundary.
