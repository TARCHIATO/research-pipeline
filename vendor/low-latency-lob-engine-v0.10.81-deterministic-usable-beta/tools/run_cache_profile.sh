#!/usr/bin/env bash
set -euo pipefail

capture=${1:?usage: run_cache_profile.sh capture.pcap [build_dir]}
build_dir=${2:-build}
tool="${build_dir}/performance_capture"
test -x "$tool"
command -v perf >/dev/null 2>&1 || { echo "perf is required on Linux" >&2; exit 2; }
perf stat -r 5 -e cycles,instructions,cache-references,cache-misses,dtlb_loads,dtlb_load_misses.walk_completed \
  "$tool" "$capture" 1000000 256 >/dev/null
