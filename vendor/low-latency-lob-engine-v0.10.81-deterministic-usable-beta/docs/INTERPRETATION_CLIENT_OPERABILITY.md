# Interpretation client operability evidence

Version 0.10.80 makes the Prometheus textfile a bounded, persistent diagnosis
record for the interpretation-client process. Evidence is emitted by the same
temporary-file, flush, and atomic-rename transaction as supervisor and rotation
policy metrics.

## Runtime identity and startup

`lob_interpretation_client_runtime_info` has two bounded labels:

- `delivery_mode`: `disabled`, `flat_file`, `standalone_segmented`, or
  `chained`;
- `startup_outcome`: `not_configured`, `delivery_opened`, a selected,
  initialized, repaired, or migrated segmented authority, or the precise
  startup stage that refused operation.

Labels are selected only from compiled constants. Paths, sessions, instruments,
and error strings are never labels.

The authority gauges report the last accepted generation, active epoch, and
active-catalog segment count. Zero means that no durable authority was selected,
not generation zero of an authority.

## Rotation evidence

`lob_interpretation_client_delivery_rotation_routes_total` is emitted for the
fixed routes `standalone`, `within_epoch`, and `epoch_transition`. The last
attempt is exposed by
`lob_interpretation_client_delivery_rotation_last_result` with bounded `route`
and `status` labels. Policy counters continue to explain admission and backoff;
sink counters explain handoff results; route evidence identifies the authority
transaction that was attempted.

## Terminal evidence and exit codes

`lob_interpretation_client_runtime_terminal` is zero with reason `running`
until shutdown begins. The final successful publication sets it to one and
records a bounded reason. `lob_interpretation_client_runtime_exit_code` records
the process result planned after that publication:

- `0`: clean signal or requested stop;
- `2`: reconnect budget exhausted;
- `3`: metrics publication failed;
- `4`: durable delivery startup, runtime, or rotation failed closed;
- `64`: command-line or configuration rejection before runtime construction.

Configuration rejection is represented by its JSON stderr event because no
validated metrics path exists yet. Metrics publication failure is likewise
represented by `interpretation_client_metrics_write_failed` and exit code 3,
because the evidence channel itself is unavailable.

## Incident triage

Read the final file in this order: terminal reason and exit code, readiness,
startup outcome, authority generation/epoch, last rotation route/status, then
the supervisor, policy, and sink counters. Never repair authority by selecting
a backup manually; preserve the artifacts and use the documented recovery or
qualification tooling.

The operability test proves clean-stop evidence, pre-supervisor startup refusal,
reconnect exhaustion, and route-specific fail-closed rotation. Existing crash
and returned-I/O campaigns prove authority behavior beneath those outcomes.
