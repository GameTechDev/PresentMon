#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Full in-tree clang-tidy over PresentMon/ and tests/ (see repo .clang-tidy). Never scans _deps.
# Not run by default from build-product.sh; invoke directly or use PMON_RUN_CLANG_TIDY=1 ./scripts/build-product.sh
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${PMON_BUILD_DIR:-${repo_root}/build/clang-debug}"
config_file="${repo_root}/.clang-tidy"
header_filter="^${repo_root}/(PresentMon|tests)/.*"
jobs="${PMON_CLANG_TIDY_J:-$(nproc)}"

if [[ ! -f "${build_dir}/compile_commands.json" ]]; then
	echo "run-clang-tidy: missing compile_commands.json in ${build_dir}; configure first (e.g. cmake --preset clang-debug)" >&2
	exit 1
fi

if ! command -v clang-tidy >/dev/null 2>&1; then
	echo "run-clang-tidy: clang-tidy not found in PATH" >&2
	exit 1
fi

echo "run-clang-tidy: checking PresentMon/ and tests/ (${jobs} jobs, build ${build_dir})"

mapfile -d '' sources < <(find "${repo_root}/PresentMon" "${repo_root}/tests" -name '*.cpp' -print0)
if ((${#sources[@]} == 0)); then
	echo "run-clang-tidy: no .cpp files under PresentMon/ or tests/" >&2
	exit 1
fi

export PMON_CLANG_TIDY_BUILD_DIR="${build_dir}"
export PMON_CLANG_TIDY_CONFIG="${config_file}"
export PMON_CLANG_TIDY_HEADER_FILTER="${header_filter}"

run_one() {
	clang-tidy -p "${PMON_CLANG_TIDY_BUILD_DIR}" \
		--config-file="${PMON_CLANG_TIDY_CONFIG}" \
		--header-filter="${PMON_CLANG_TIDY_HEADER_FILTER}" \
		-warnings-as-errors='*' \
		-quiet \
		"$1"
}

export -f run_one

set +e
printf '%s\0' "${sources[@]}" | xargs -0 -P "${jobs}" -I {} bash -c 'run_one "$1"' _ {}
xargs_status=$?
set -e

if ((xargs_status != 0)); then
	echo "run-clang-tidy: failed (xargs exit ${xargs_status}; 123 = one or more TUs failed tidy)" >&2
	exit 1
fi

echo "run-clang-tidy: OK (${#sources[@]} translation units)"
