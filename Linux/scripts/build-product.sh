#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Build PresentMon product targets; compiler warnings are errors (see cmake/PmonWarningFlags.cmake).
# clang-tidy is opt-in: set PMON_RUN_CLANG_TIDY=1 to run scripts/run-clang-tidy.sh after the build.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${PMON_BUILD_DIR:-${repo_root}/build/clang-debug}"

if [[ ! -f "${build_dir}/build.ninja" && ! -f "${build_dir}/Makefile" ]]; then
	echo "build-product: missing build tree at ${build_dir}; configure first (e.g. cmake --preset clang-debug)" >&2
	exit 1
fi

echo "build-product: building in ${build_dir}"
cmake --build "${build_dir}" -j"$(nproc)"

if [[ "${PMON_RUN_CLANG_TIDY:-}" == "1" ]]; then
	"${repo_root}/scripts/run-clang-tidy.sh"
elif [[ "${PMON_SKIP_CLANG_TIDY:-}" == "1" ]]; then
	echo "build-product: clang-tidy skipped (default; PMON_SKIP_CLANG_TIDY is deprecated—omit it or use PMON_RUN_CLANG_TIDY=1 to run tidy)" >&2
fi
