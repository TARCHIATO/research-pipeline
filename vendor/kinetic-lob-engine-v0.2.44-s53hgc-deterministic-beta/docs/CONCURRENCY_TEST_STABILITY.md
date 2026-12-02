# Concurrency Test Stabilization

## Root cause and scope

The two failures were progress assumptions in the test harness, not evidence that the asserted payload values were incorrect. A release/acquire `start` flag only orders events after a thread observes it; it does not ensure that the thread is scheduled before another thread finishes a bounded loop.

- `clock_profile_publisher`: the producer could publish every update and set `done` before the reader performed a read. The final assertion `valid_reads != 0` then failed without testing a concurrent snapshot.
- `leased_profile_rotation`: the consumer could finish all 2,000 observations against the initial profile before the writer published a replacement. `maximum_generation > 1` then failed without implying a corrupted profile.

No numerical kernel, engine publication primitive, trading rule or production lock was changed.

## Synchronization changes

The publisher test acknowledges an observed generation newer than the initial snapshot before the producer can finish. `atomic::wait/notify_one` and release/acquire ordering create an explicit progress handshake. The remaining 19,999 publications still run concurrently with the reader. A final coherent read after joining also verifies the final generation and payload. The original checksum and invalid-read assertions remain intact.

The rotation test uses a two-party C++20 barrier after the first, midpoint and final publication, aligned with the consumer's first, midpoint and final observation. A checkpoint marker prevents a transient failed bounded refresh from entering a barrier twice. Publication and refresh loops between milestones remain concurrent. The original 2,000 observations,10,000 publications, expiry checks and latency-admission assertions are retained; the final observed generation assertion is stronger than before.

The waiting operations belong only to tests, not the engine hot path. No sleeps, timing thresholds, removed assertions or retry-until-pass masking were introduced.

## Validation

Each repaired case passed 20 consecutive repetitions in Release and 20 consecutive repetitions under ThreadSanitizer, using `ctest --repeat until-fail:20`. The complete 104-case Release suite and the ASan/UBSan suite also passed. Logs and commands are retained with the final review evidence. Clean sanitizer runs provide dynamic evidence for these executions, not a proof of all possible interleavings.
