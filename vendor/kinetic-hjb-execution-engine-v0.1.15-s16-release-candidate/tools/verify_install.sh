#!/usr/bin/env sh
set -eu

project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work_root=${TMPDIR:-/tmp}/kinetic-hjb-package-verification
build_root=${work_root}/build
install_root=${work_root}/install
consumer_build_root=${work_root}/consumer-build

rm -rf "${work_root}"

cmake -S "${project_root}" -B "${build_root}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DKINETIC_HJB_BUILD_TESTS=OFF \
    -DKINETIC_HJB_BUILD_EXAMPLES=OFF
cmake --build "${build_root}" --parallel
cmake --install "${build_root}" --prefix "${install_root}"

cmake -S "${project_root}/tests/package_consumer" -B "${consumer_build_root}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="${install_root}"
cmake --build "${consumer_build_root}" --parallel
"${consumer_build_root}/package_consumer"

echo "installed-package smoke test passed"

