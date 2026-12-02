#!/usr/bin/env bash

set -euo pipefail

core="${1:-2}"
runs="${2:-5}"
build_dir="${3:-build-linux-performance}"
result_root="${4:-performance-results}"
target_p99_ns="250"

if [[ "$(uname -s)" != "Linux" || "$(uname -m)" != "x86_64" ]]; then
    echo "error: this protocol requires Linux x86-64" >&2
    exit 2
fi

if [[ ! "${core}" =~ ^[0-9]+$ || ! "${runs}" =~ ^[1-9][0-9]*$ ]] ||
    (( runs < 5 )); then
    echo "usage: $0 [cpu_core] [runs] [build_dir] [result_root]" >&2
    exit 2
fi

for command in cmake taskset perf awk lscpu; do
    if ! command -v "${command}" >/dev/null 2>&1; then
        echo "error: required command not found: ${command}" >&2
        exit 2
    fi
done

timestamp="$(date -u +%Y%m%dT%H%M%SZ)"
result_dir="${result_root}/${timestamp}"
mkdir -p "${result_dir}"

cmake -S . -B "${build_dir}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=OFF \
    -DMSB_BUILD_DEMO=ON \
    -DMSB_NATIVE_ARCH=ON \
    -DMSB_WARNINGS_AS_ERRORS=ON
cmake --build "${build_dir}" --target fmd_benchmark --parallel 2

benchmark="${build_dir}/fmd_benchmark"
metadata="${result_dir}/metadata.txt"
{
    uname -a
    lscpu
    cmake --version
    "${CXX:-c++}" --version
    echo "cpu_core=${core}"
    echo "runs=${runs}"
    echo "target_p99_ns=${target_p99_ns}"
    if [[ -r "/sys/devices/system/cpu/cpu${core}/cpufreq/scaling_governor" ]]; then
        printf 'governor='
        cat "/sys/devices/system/cpu/cpu${core}/cpufreq/scaling_governor"
    fi
} >"${metadata}" 2>&1

csv="${result_dir}/p99.csv"
echo "run,p99_ns" >"${csv}"
for ((run = 1; run <= runs; ++run)); do
    output="${result_dir}/run-${run}.txt"
    taskset -c "${core}" "${benchmark}" >"${output}"
    p99="$(awk -F': ' '/^per-call p99 ns:/ {print $2}' "${output}")"
    if [[ -z "${p99}" ]]; then
        echo "error: p99 missing from ${output}" >&2
        exit 3
    fi
    echo "${run},${p99}" >>"${csv}"
done

perf stat \
    -e cycles,instructions,branches,branch-misses,cache-references,cache-misses \
    -o "${result_dir}/perf-stat.txt" \
    taskset -c "${core}" "${benchmark}" --perf-loops 20 \
    >"${result_dir}/perf-loop.txt"

summary="${result_dir}/summary.txt"
verdict=0
awk -F, -v target="${target_p99_ns}" '
    NR > 1 {
        values[++count] = $2;
        if ($2 >= target) failures++;
        if ($2 > maximum) maximum = $2;
    }
    END {
        printf "runs=%d\nmaximum_p99_ns=%.2f\n", count, maximum;
        printf "target_p99_ns=%.2f\n", target;
        printf "verdict=%s\n", failures == 0 ? "PASS" : "FAIL";
        exit failures == 0 ? 0 : 1;
    }
' "${csv}" >"${summary}" || verdict=$?

cat "${summary}"
echo "results=${result_dir}"
exit "${verdict}"
