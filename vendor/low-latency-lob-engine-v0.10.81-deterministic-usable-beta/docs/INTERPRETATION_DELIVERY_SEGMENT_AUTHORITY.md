# Interpretation Delivery Segment Authority

## Scope

Version 0.10.45 adds the restart-time authority selector for segmented
interpretation delivery. It restores the named primary catalog, validates the
complete referenced topology, and returns the exact active segment path and
its fully observed descriptor.

The selector performs no mutation, opens no writer, and does not activate
runtime rotation. A caller may use the selected path to construct the
asynchronous writer only after selection has completed and released all scan
leases.

## Selection contract

`InterpretationDeliverySegmentAuthority::select_primary` requires:

- non-empty, null-free, distinct delivery-base and catalog paths;
- a bounded, self-digested catalog that passes structural and continuity
  validation;
- every sealed descriptor to match its entire canonical file exactly;
- the active file to be either an exact descriptor match or a valid append-only
  extension of the cataloged committed prefix;
- unchanged bytes across that prefix, proven by SHA-256;
- non-regressing byte, record, and transaction counts;
- unchanged first source, first Kinetic sequence, and initial snapshot
  semantics for a non-empty published prefix;
- a complete transaction-aware scan of the active file with no writer holding
  its exclusive lease.

Success returns the complete catalog identity, canonical active path, and
observed active descriptor. Invalid configuration, catalog restoration failure,
and topology disagreement remain distinguishable.

## Primary-only policy

The selector deliberately does not choose among retained backups. A backup is
a valid historical catalog, but it is not necessarily the current authority.
After a newer primary was published, output may already have resumed in its
successor. Falling back to an older catalog could reopen the previously sealed
segment and duplicate or reorder delivery records.

A future retained-catalog fallback requires a higher-level durable binding to
the intended delivery generation, comparable to the persistence manifest used
for journal restart. Until such an artifact exists, an unreadable or invalid
primary fails closed.

## Shared rotation invariant

The offline rotation transaction now consumes this same selector. Restart and
rotation therefore share one implementation of sealed-file exactness and
active-prefix extension. This removes the risk of accepting a topology during
rotation that restart would later reject, or vice versa.

## Verification

Focused tests cover exact primary selection, active growth beyond a published
prefix, empty-successor selection after rotation, missing sealed files,
exclusive writer contention, committed-prefix mutation, missing catalogs, and
invalid path relationships. The existing rotation and asynchronous handoff
tests run against the shared selector unchanged.
