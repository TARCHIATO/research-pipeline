#!/usr/bin/env sh
set -eu

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "usage: $0 <primary-c++> <secondary-c++|-> [report-directory]" >&2
    exit 2
fi

primary_compiler=$1
secondary_compiler=$2
requested_report_root=${3:-}
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
qualification_root=$(mktemp -d "${TMPDIR:-/tmp}/kinetic-hjb-qualification.XXXXXX")
log_root=${qualification_root}/logs
install_root=${qualification_root}/install
mkdir -p "${log_root}"

cleanup() {
    rm -rf "${qualification_root}"
}
trap cleanup EXIT HUP INT TERM

if [ ! -x "${primary_compiler}" ]; then
    echo "primary compiler is not executable: ${primary_compiler}" >&2
    exit 1
fi
if [ "${secondary_compiler}" != "-" ] && [ ! -x "${secondary_compiler}" ]; then
    echo "secondary compiler is not executable: ${secondary_compiler}" >&2
    exit 1
fi

run_logged() {
    run_label=$1
    shift
    run_log=${log_root}/${run_label}.log
    echo "==> ${run_label}"
    if "$@" >"${run_log}" 2>&1; then
        cat "${run_log}"
    else
        run_status=$?
        cat "${run_log}" >&2
        echo "qualification step failed: ${run_label}" >&2
        exit "${run_status}"
    fi
}

primary_release=${qualification_root}/primary-release
run_logged primary-configure \
    cmake -S "${project_root}" -B "${primary_release}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER="${primary_compiler}"
run_logged primary-build cmake --build "${primary_release}" --parallel 2
run_logged primary-tests \
    ctest --test-dir "${primary_release}" --output-on-failure

if [ "${secondary_compiler}" != "-" ]; then
    secondary_release=${qualification_root}/secondary-release
    run_logged secondary-configure \
        cmake -S "${project_root}" -B "${secondary_release}" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_CXX_COMPILER="${secondary_compiler}"
    run_logged secondary-build cmake --build "${secondary_release}" --parallel 2
    run_logged secondary-tests \
        ctest --test-dir "${secondary_release}" --output-on-failure
fi

run_logged install-package \
    cmake --install "${primary_release}" --prefix "${install_root}"

consumer_build=${qualification_root}/consumer
run_logged consumer-configure \
    cmake -S "${project_root}/tests/package_consumer" -B "${consumer_build}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER="${primary_compiler}" \
    -DCMAKE_PREFIX_PATH="${install_root}"
run_logged consumer-build cmake --build "${consumer_build}" --parallel 2
run_logged consumer-run "${consumer_build}/package_consumer"

asan_build=${qualification_root}/asan-ubsan
run_logged asan-configure \
    cmake -S "${project_root}" -B "${asan_build}" \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CXX_COMPILER="${primary_compiler}" \
    -DKINETIC_HJB_BUILD_EXAMPLES=OFF \
    -DKINETIC_HJB_ENABLE_CODEGEN_AUDIT=OFF \
    -DKINETIC_HJB_ENABLE_SANITIZERS=ON
run_logged asan-build cmake --build "${asan_build}" --parallel 2
run_logged asan-tests ctest --test-dir "${asan_build}" --output-on-failure

tsan_build=${qualification_root}/tsan
run_logged tsan-configure \
    cmake -S "${project_root}" -B "${tsan_build}" \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CXX_COMPILER="${primary_compiler}" \
    -DKINETIC_HJB_BUILD_EXAMPLES=OFF \
    -DKINETIC_HJB_ENABLE_CODEGEN_AUDIT=OFF \
    -DKINETIC_HJB_ENABLE_THREAD_SANITIZER=ON
run_logged tsan-build cmake --build "${tsan_build}" --parallel 2
run_logged tsan-tests ctest --test-dir "${tsan_build}" --output-on-failure

fastmath_build=${qualification_root}/fastmath
run_logged fastmath-configure \
    cmake -S "${project_root}" -B "${fastmath_build}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER="${primary_compiler}" \
    -DKINETIC_HJB_BUILD_EXAMPLES=OFF \
    -DKINETIC_HJB_ENABLE_CODEGEN_AUDIT=OFF \
    -DKINETIC_HJB_ENABLE_FAST_MATH=ON
run_logged fastmath-build cmake --build "${fastmath_build}" --parallel 2
run_logged fastmath-tests ctest --test-dir "${fastmath_build}" --output-on-failure

benchmark_build=${qualification_root}/benchmark
run_logged benchmark-configure \
    cmake -S "${project_root}" -B "${benchmark_build}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER="${primary_compiler}" \
    -DKINETIC_HJB_BUILD_TESTS=OFF \
    -DKINETIC_HJB_BUILD_EXAMPLES=OFF \
    -DKINETIC_HJB_BUILD_BENCHMARKS=ON \
    -DKINETIC_HJB_ENABLE_NATIVE_ARCH=ON
run_logged benchmark-build cmake --build "${benchmark_build}" --parallel 2
run_logged benchmark-run "${benchmark_build}/benchmarks/kinetic_hjb_benchmark"

if [ -n "${requested_report_root}" ]; then
    report_root=${requested_report_root}
    mkdir -p "${report_root}"
    cp "${log_root}"/*.log "${report_root}/"
    {
        echo "kinetic HJB release qualification: passed"
        echo "date: $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
        echo "primary: $("${primary_compiler}" --version | sed -n '1p')"
        if [ "${secondary_compiler}" != "-" ]; then
            echo "secondary: $("${secondary_compiler}" --version | sed -n '1p')"
        else
            echo "secondary: skipped"
        fi
    } >"${report_root}/qualification-summary.txt"
    echo "qualification reports: ${report_root}"
fi

echo "complete release qualification passed"
