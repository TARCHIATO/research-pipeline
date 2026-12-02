# Interpretation Client Automatic Rotation Failure Campaign

Version 0.10.55 validates automatic rotation through the complete
`run_interpretation_client` lifecycle rather than invoking the asynchronous
sink directly.

## Verification seam

`InterpretationClientRuntimeHooks` accepts a persistence-boundary observer for
one direct runtime invocation. The production entry point uses the default
null observer, and no configuration file key, environment variable, socket,
or remote request can install one. The hook therefore cannot expand the
production control plane.

## Abrupt-exit campaign

Nineteen child processes terminate at every asynchronous handoff and durable
rotation boundary from admission closure through successor worker restart.
After each exit, the parent independently selects the primary catalog and
requires the exact expected generation: generation 1 before authority
publication and generation 2 after publication.

## Returned-operation campaign

Fifteen cases inject one returned failure across successor creation and sync,
catalog temporary publication, retained-backup update, atomic publication, and
catalog-directory durability. The client must return delivery exit code 4 and
must not continue producing through an authority-sensitive failure.

## Convergence proof

Every crash and returned-failure case then starts an uninstrumented client. If
the old authority remained primary, the client retries the interrupted
automatic rotation; if the new authority was published, it selects its empty
successor. The test appends one further live record and starts the client again,
requiring generation 3, three verified segments, an empty active segment, no
catalog temporary, and a complete cryptographic topology verification.
