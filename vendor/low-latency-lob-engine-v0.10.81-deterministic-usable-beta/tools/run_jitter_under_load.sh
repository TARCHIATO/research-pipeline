#!/usr/bin/env bash
set -euo pipefail

capture=${1:?usage: run_jitter_under_load.sh capture.pcap [build_dir] [workers] [runs]}
build_dir=${2:-build}
workers=${3:-$(sysctl -n hw.ncpu 2>/dev/null || nproc)}
runs=${4:-10}
tool="${build_dir}/performance_capture"
test -x "$tool"
load_pids=()
cleanup() { for pid in "${load_pids[@]:-}"; do kill "$pid" 2>/dev/null || true; done; }
trap cleanup EXIT INT TERM
for ((i=0; i<workers; ++i)); do yes >/dev/null & load_pids+=("$!"); done
for ((run=1; run<=runs; ++run)); do
  "$tool" "$capture" 1000000 256 | tail -n 1 | sed "s/^/$run,/"
done
