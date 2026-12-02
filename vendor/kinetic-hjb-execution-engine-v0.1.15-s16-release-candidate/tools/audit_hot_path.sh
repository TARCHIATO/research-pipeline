#!/usr/bin/env sh
set -eu

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "usage: $0 <c++-compiler> <project-root> [report-directory]" >&2
    exit 2
fi

compiler_path=$1
project_root=$2
requested_report_root=${3:-}
temporary_report=0

if [ -n "${requested_report_root}" ]; then
    report_root=${requested_report_root}
    mkdir -p "${report_root}"
else
    report_root=$(mktemp -d "${TMPDIR:-/tmp}/kinetic-hjb-codegen.XXXXXX")
    temporary_report=1
fi

cleanup() {
    if [ "${temporary_report}" -eq 1 ]; then
        rm -rf "${report_root}"
    fi
}
trap cleanup EXIT HUP INT TERM

probe_source=${project_root}/tools/codegen_probe.cpp
include_root=${project_root}/include
object_file=${report_root}/hot_path.o
assembly_file=${report_root}/hot_path.s
undefined_file=${report_root}/undefined-symbols.txt
defined_file=${report_root}/defined-symbols.txt
disassembly_file=${report_root}/disassembly.txt
remarks_file=${report_root}/inlining.txt

if [ ! -f "${probe_source}" ]; then
    echo "code-generation probe not found: ${probe_source}" >&2
    exit 1
fi

"${compiler_path}" \
    -std=c++20 -O3 -DNDEBUG -march=native \
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Werror \
    -I"${include_root}" \
    -c "${probe_source}" -o "${object_file}"

"${compiler_path}" \
    -std=c++20 -O3 -DNDEBUG -march=native -fverbose-asm \
    -I"${include_root}" \
    -S "${probe_source}" -o "${assembly_file}"

nm -u "${object_file}" | c++filt >"${undefined_file}"
nm "${object_file}" | c++filt >"${defined_file}"

for probe_name in \
    kinetic_hjb_probe_rate \
    kinetic_hjb_probe_evaluation \
    kinetic_hjb_probe_rk4_update \
    kinetic_hjb_probe_exact_update \
    kinetic_hjb_probe_counted_update \
    kinetic_hjb_probe_counter_snapshot
do
    if ! grep -q "${probe_name}" "${defined_file}"; then
        echo "missing code-generation probe: ${probe_name}" >&2
        exit 1
    fi
done

forbidden_symbols='operator new|operator delete|malloc|calloc|realloc|pthread_mutex|__cxa_throw|__cxa_allocate_exception|syscall|futex|clock_gettime'
if grep -E "${forbidden_symbols}" "${undefined_file}"; then
    echo "forbidden runtime dependency found in a hot-path probe" >&2
    exit 1
fi

out_of_line_internals='fill_riccati_grid|fill_exact_grid|rk4_step|interpolate_a|acquire_latest_snapshot'
if grep -E "${out_of_line_internals}" "${defined_file}"; then
    echo "a required hot-path helper was not inlined" >&2
    exit 1
fi

compiler_banner=$("${compiler_path}" --version | sed -n '1p')
case "${compiler_banner}" in
    *clang*)
        "${compiler_path}" \
            -std=c++20 -O3 -DNDEBUG -march=native \
            -Rpass=inline -Rpass-missed=inline \
            -I"${include_root}" \
            -c "${probe_source}" -o /dev/null 2>"${remarks_file}"
        ;;
    *)
        "${compiler_path}" \
            -std=c++20 -O3 -DNDEBUG -march=native \
            -fopt-info-inline="${remarks_file}" \
            -I"${include_root}" \
            -c "${probe_source}" -o /dev/null
        ;;
esac

if command -v llvm-objdump >/dev/null 2>&1; then
    llvm-objdump -d --demangle "${object_file}" >"${disassembly_file}"
elif [ -x /opt/homebrew/opt/llvm/bin/llvm-objdump ]; then
    /opt/homebrew/opt/llvm/bin/llvm-objdump -d --demangle "${object_file}" \
        >"${disassembly_file}"
else
    objdump -d "${object_file}" >"${disassembly_file}"
fi

echo "hot-path code-generation audit passed"
echo "compiler: ${compiler_banner}"
echo "object bytes: $(wc -c <"${object_file}" | tr -d ' ')"
echo "assembly lines: $(wc -l <"${assembly_file}" | tr -d ' ')"
echo "undefined symbols: $(wc -l <"${undefined_file}" | tr -d ' ')"
echo "report directory: ${report_root}"
