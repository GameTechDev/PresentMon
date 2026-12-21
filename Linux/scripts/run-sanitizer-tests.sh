#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Run the unit tests (ctest label "unit") from a sanitizer preset build tree.
# Usage: scripts/run-sanitizer-tests.sh [clang-asan|clang-tsan] [extra ctest args...]
#
# Known test framework limitation: Catch2 3.7.1 assertion macros are not thread safe. Tests must assert only on the
# thread that runs the test case; worker threads record outcomes with tests/unit/DeferredChecks.h. The dependency is
# deliberately not changed for this.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
preset="${1:-clang-asan}"
if [[ $# -gt 0 ]]; then
	shift
fi
build_dir="${repo_root}/build/${preset}"

case "${preset}" in
clang-asan | clang-tsan) ;;
*)
	echo "run-sanitizer-tests.sh: preset must be clang-asan or clang-tsan, got: ${preset}" >&2
	exit 2
	;;
esac

if [[ ! -d "${build_dir}" ]]; then
	echo "run-sanitizer-tests.sh: build directory not found: ${build_dir} (cmake --preset ${preset})" >&2
	exit 1
fi

# llvm-symbolizer can crash on build-id lookup on some hosts, which hides sanitizer reports. Wrap the newest
# installed symbolizer with flags that skip the debuginfod and debug-file lookups, and keep the wrapper in the build tree.
symbolizer="$(command -v llvm-symbolizer || true)"
if [[ -z "${symbolizer}" ]]; then
	symbolizer="$(ls /usr/bin/llvm-symbolizer-* 2>/dev/null | sort -V | tail -n 1 || true)"
fi
tools_dir="${build_dir}/sanitizer-tools"
mkdir -p "${tools_dir}"
wrapper="${tools_dir}/llvm-symbolizer"
if [[ -n "${symbolizer}" ]]; then
	printf '#!/bin/sh\nexec "%s" --debug-file-directory=/nonexistent --no-debuginfod "$@"\n' "${symbolizer}" >"${wrapper}"
	chmod +x "${wrapper}"
fi

if [[ "${preset}" == "clang-asan" ]]; then
	san_opts="detect_stack_use_after_return=1"
	[[ -n "${symbolizer}" ]] && san_opts="external_symbolizer_path=${wrapper}:${san_opts}"
	export ASAN_OPTIONS="${san_opts}${ASAN_OPTIONS:+:${ASAN_OPTIONS}}"
else
	# The fork tests start threads in the forked child on purpose. TSan aborts such a child unless die_after_fork=0,
	# and it cannot track the child's threads afterwards, so the child side is not race-checked.
	tsan_opts="die_after_fork=0"
	[[ -n "${symbolizer}" ]] && tsan_opts="external_symbolizer_path=${wrapper}:${tsan_opts}"
	export TSAN_OPTIONS="${tsan_opts}${TSAN_OPTIONS:+:${TSAN_OPTIONS}}"
fi

ctest --test-dir "${build_dir}" -L unit -j "$(nproc)" --output-on-failure "$@"
