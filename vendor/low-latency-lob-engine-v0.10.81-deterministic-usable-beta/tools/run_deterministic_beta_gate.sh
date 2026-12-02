#!/usr/bin/env bash
set -euo pipefail

source_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
gate_root=${1:-"${TMPDIR:-/tmp}/lob-engine-beta-gate-$(date +%Y%m%d%H%M%S)"}
jobs=${LOB_BETA_GATE_JOBS:-4}
release_dir="${gate_root}/release"
sanitizer_dir="${gate_root}/sanitizers"
install_dir="${gate_root}/install"

mkdir -p "${gate_root}"

echo "beta_gate.source=${source_dir}"
echo "beta_gate.root=${gate_root}"
echo "beta_gate.compiler=$(${CXX:-c++} --version | head -n 1)"

cmake -S "${source_dir}" -B "${release_dir}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DLOB_USE_NATIVE_ARCH=OFF
cmake --build "${release_dir}" -j "${jobs}"
ctest --test-dir "${release_dir}" --output-on-failure

release_probe=$(${release_dir}/deterministic_replay_probe)
for iteration in 1 2 3; do
    observed=$(${release_dir}/deterministic_replay_probe)
    if [[ "${observed}" != "${release_probe}" ]]; then
        echo "beta_gate.error=release_replay_diverged iteration=${iteration}" >&2
        exit 1
    fi
done

sanitizer_flags="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake -S "${source_dir}" -B "${sanitizer_dir}" \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF \
    -DLOB_USE_NATIVE_ARCH=OFF \
    -DCMAKE_CXX_FLAGS="${sanitizer_flags}" \
    -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build "${sanitizer_dir}" -j "${jobs}"

if [[ $(uname -s) == Darwin ]]; then
    export ASAN_OPTIONS="detect_leaks=0:halt_on_error=1"
else
    export ASAN_OPTIONS="detect_leaks=1:halt_on_error=1"
fi
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"
ctest --test-dir "${sanitizer_dir}" --output-on-failure

sanitizer_probe=$(${sanitizer_dir}/deterministic_replay_probe)
if [[ "${sanitizer_probe}" != "${release_probe}" ]]; then
    echo "beta_gate.error=cross_build_replay_diverged" >&2
    echo "release:${release_probe}" >&2
    echo "sanitizers:${sanitizer_probe}" >&2
    exit 1
fi

cmake --install "${release_dir}" --prefix "${install_dir}"
cmake --build "${release_dir}" --target package -j "${jobs}"

echo "${release_probe}"
echo "beta_gate.release_tests=passed"
echo "beta_gate.sanitizer_tests=passed"
echo "beta_gate.cross_build_replay=passed"
echo "beta_gate.install=${install_dir}"
echo "beta_gate.package=passed"
