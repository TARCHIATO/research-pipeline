# Two deterministic 1,000-packet profiles without duplicated DSL lines.
session LOADTEST01

# Burst: all copies receive the same capture timestamp and are emitted without
# pacing when no command-level interval overrides this value.
packet sequence=1
S locate=0 tracking=1 timestamp=1 event=O
repeat count=999 interval_ns=0

# Sustained profile: one packet every microsecond.
packet sequence=1001
S locate=0 tracking=2 timestamp=2 event=Q
repeat count=999 interval_ns=1000

end
