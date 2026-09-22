#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Run ctest integration tests with the logged-in user's graphical session environment.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/graphical-session-env.sh
source "${root}/scripts/graphical-session-env.sh"
# shellcheck source=scripts/validation-targets-env.sh
source "${root}/scripts/validation-targets-env.sh"

build_dir=""
ctest_args=()
while [[ $# -gt 0 ]]; do
	case "$1" in
	--build-dir)
		build_dir="$2"
		shift 2
		;;
	--preset)
		build_dir="${root}/build/$2"
		shift 2
		;;
	--)
		shift
		ctest_args+=("$@")
		break
		;;
	*)
		ctest_args+=("$1")
		shift
		;;
	esac
done

if [[ -z "${build_dir}" ]]; then
	for candidate in \
		"${root}/build/clang-debug" \
		"${root}/build/clang-release"; do
		if [[ -f "${candidate}/CTestTestfile.cmake" ]]; then
			build_dir="${candidate}"
			break
		fi
	done
fi

if [[ -z "${build_dir}" || ! -f "${build_dir}/CTestTestfile.cmake" ]]; then
	echo "error: could not find a CMake build tree (use --build-dir or --preset)" >&2
	exit 1
fi

if [[ -z "${DISPLAY:-}" && -z "${WAYLAND_DISPLAY:-}" ]]; then
	echo "error: no graphical session for user ${username} (uid ${uid})" >&2
	echo "  log in on a local Wayland/X11 seat, then re-run this script." >&2
	if command -v loginctl >/dev/null 2>&1; then
		echo "  active sessions:" >&2
		loginctl list-sessions --no-legend 2>/dev/null | awk -v u="${uid}" '$2 == u {print "    " $0}' >&2 || true
	fi
	exit 1
fi

echo "Using graphical session: DISPLAY=${DISPLAY:-<unset>} WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-<unset>} XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-<unset>}"
cd "${build_dir}"
exec ctest -L integration --output-on-failure "${ctest_args[@]}"
