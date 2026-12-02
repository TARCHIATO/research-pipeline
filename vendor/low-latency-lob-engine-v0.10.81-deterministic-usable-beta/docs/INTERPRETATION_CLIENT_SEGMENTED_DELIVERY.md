# Interpretation Client Segmented Delivery

## Scope

Version 0.10.50 activates segmented durable output as an explicit opt-in mode
of `lob-interpretation-client`. It composes the previously isolated bootstrap,
active-tail recovery, primary selector, and asynchronous writer. Automatic
rotation remains disabled; this version establishes safe startup ownership.

## Configuration

Under `[output]`, segmented mode requires both:

```ini
delivery_segment_base_path = /var/lib/lob/interpretation
delivery_segment_catalog_path = /var/lib/lob/interpretation.catalog
delivery_segment_catalog_retention = 2
```

`delivery_file_path` must be empty because flat and segmented authority models
are mutually exclusive. Catalog retention is bounded to 2 through 64.
Segmented mode requires `delivery_sync_mode` to be `data` or `full` and requires
`delivery_repair_incomplete_tail = true`.

The existing queue, transaction, record, and file bounds also constrain the
segment writer and bootstrap/recovery scanners. The configured maximum file
size becomes the maximum active-segment size.

## Startup sequence

The client first attempts exclusive primary recovery. A valid existing
authority is selected, and a scanner-classified incomplete active tail is
repaired before the asynchronous sink is created. If and only if no primary
catalog can be restored, the client invokes conservative bootstrap. A corrupt
or ambiguous existing catalog is still rejected by bootstrap and cannot be
silently replaced.

The sink receives only the canonical active path returned by recovery or
bootstrap. Its own tail repair is disabled in segmented mode because recovery
has already completed that mutation under the topology lease. Failure of any
authority step terminates startup with the existing durable-output exit code 4.

Structured lifecycle events distinguish initialized, selected, repaired,
bootstrap-failed, and recovery-failed outcomes.

## Verification and remaining work

Configuration tests cover path pairing, flat/segmented exclusion, retention
bounds, durability requirements, fresh generation-1 startup, idempotent
restart, and restart after an interrupted transaction. The resulting primary
catalog and empty active descriptor are selected independently after each run.

Version 0.10.50 itself does not trigger `rotate_segment`. Active-segment
telemetry was added in 0.10.51, the bounded policy in 0.10.52, and opt-in client
activation in 0.10.53. See
[`INTERPRETATION_CLIENT_AUTOMATIC_ROTATION.md`](INTERPRETATION_CLIENT_AUTOMATIC_ROTATION.md)
for the current runtime contract.
