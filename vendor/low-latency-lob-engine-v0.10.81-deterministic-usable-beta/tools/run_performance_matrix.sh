#!/usr/bin/env bash
set -euo pipefail

capture=${1:?usage: run_performance_matrix.sh capture.pcap [build_dir] [output.csv]}
build_dir=${2:-build}
output=${3:-performance-matrix.csv}
tool="${build_dir}/performance_capture"
test -x "$tool"
printf 'capture,order_capacity,archive_batch,packets,messages,elapsed_s,messages_per_s,parse_mean_ns,parse_p99_ns,decode_inclusive_mean_ns,decode_inclusive_p99_ns,book_mean_ns,book_p99_ns,publish_enqueue_mean_ns,publish_enqueue_p99_ns,archive_wall_ns_per_event,events_archived\n' > "$output"
for capacity in 100000 1000000 4000000; do
  for batch in 1 32 256; do
    "$tool" "$capture" "$capacity" "$batch" | tail -n 1 >> "$output"
  done
done
echo "wrote $output"
