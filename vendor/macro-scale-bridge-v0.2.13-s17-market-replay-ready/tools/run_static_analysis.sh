#!/usr/bin/env bash

set -euo pipefail

build_dir="${1:-build-static-analysis}"
clang_tidy="${CLANG_TIDY:-clang-tidy}"

for command in cmake "${clang_tidy}"; do
    if ! command -v "${command}" >/dev/null 2>&1; then
        echo "error: required command not found: ${command}" >&2
        exit 2
    fi
done

cmake -S . -B "${build_dir}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DBUILD_TESTING=ON \
    -DMSB_BUILD_TESTS=OFF \
    -DMSB_BUILD_BENCHMARKS=OFF \
    -DMSB_BUILD_DEMO=ON \
    -DMSB_BUILD_REPLAY_TOOL=ON \
    -DMSB_NATIVE_ARCH=OFF

# The pImpl destructor cannot be defaulted where Storage is incomplete. The
# preallocated 192 MiB storage also makes its 66 aggregate padding bytes
# immaterial; neither diagnostic represents a runtime defect.
common_checks="clang-analyzer-*"
common_checks+=",-clang-analyzer-optin.performance.Padding"
common_checks+=",bugprone-*"
common_checks+=",-bugprone-easily-swappable-parameters"
common_checks+=",-bugprone-narrowing-conversions"
common_checks+=",performance-*"
common_checks+=",-performance-trivially-destructible"
common_checks+=",portability-*"

warnings_as_errors="clang-analyzer-*,bugprone-*,performance-*,portability-*"
platform_arguments=()
if [[ "$(uname -s)" == "Darwin" ]]; then
    if ! command -v xcrun >/dev/null 2>&1; then
        echo "error: xcrun is required to resolve the macOS SDK" >&2
        exit 2
    fi
    sdk_path="$(xcrun --show-sdk-path)"
    platform_arguments+=(
        "--extra-arg=-isysroot"
        "--extra-arg=${sdk_path}"
    )
fi

production_sources=(
    src/FilteredMartingaleEngine.cpp
    main.cpp
)

"${clang_tidy}" -p "${build_dir}" \
    "${production_sources[@]}" \
    "${platform_arguments[@]}" \
    "--checks=${common_checks}" \
    "--warnings-as-errors=${warnings_as_errors}"

# Test executables intentionally let fixture/setup exceptions terminate the
# process, so exception-escape is enforced on production sources only.
test_checks="${common_checks},-bugprone-exception-escape"
test_sources=(
    tests/FilteredMartingaleReference.cpp
    tests/ReferenceStatistics.cpp
    tests/config_validation_smoke.cpp
    tests/engine_behavior_smoke.cpp
    tests/engine_parity_smoke.cpp
    tests/history_wraparound_smoke.cpp
    tests/horizon_bank_parity_smoke.cpp
    tests/hot_path_allocation_smoke.cpp
    tests/input_boundary_smoke.cpp
    tests/market_replay_smoke.cpp
    tests/pipeline_smoke.cpp
    tests/reference_engine_smoke.cpp
    tests/reference_statistics_smoke.cpp
    tests/robust_approximation_report.cpp
    tests/spsc_basic_smoke.cpp
    tests/spsc_concurrency_smoke.cpp
    tests/spsc_wraparound_smoke.cpp
    tools/MarketReplay.cpp
    tools/fmd_market_replay.cpp
)

"${clang_tidy}" -p "${build_dir}" \
    "${test_sources[@]}" \
    "${platform_arguments[@]}" \
    "--checks=${test_checks}" \
    "--warnings-as-errors=${warnings_as_errors}"

echo "Clang-Tidy static analysis: PASS"
