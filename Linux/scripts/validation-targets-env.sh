# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Shared paths for PresentMon-Linux validation targets (standalone apps outside the repo).
# Source from repo root: source scripts/validation-targets-env.sh
#
# Override PMON_VALIDATION_TARGETS_DIR when targets live elsewhere.

if [ -z "${PMON_VALIDATION_TARGETS_DIR:-}" ]; then
	PMON_VALIDATION_TARGETS_DIR="${HOME}/Desktop/Validation Targets"
fi

export PMON_VALIDATION_TARGETS_DIR

if [ -z "${GRAVITYMARK_DIR:-}" ]; then
	export GRAVITYMARK_DIR="${PMON_VALIDATION_TARGETS_DIR}/GravityMark"
fi

if [ -z "${PMON_VKCUBE_WIN_EXE:-}" ]; then
	export PMON_VKCUBE_WIN_EXE="${PMON_VALIDATION_TARGETS_DIR}/vkcube-win/vkcube.exe"
fi

if [ -z "${PMON_PROTON_PREFIX:-}" ]; then
	export PMON_PROTON_PREFIX="${HOME}/.local/share/Steam/steamapps/compatdata/pmon-validation"
fi

if [ -z "${STEAM_COMPAT_CLIENT_INSTALL_PATH:-}" ]; then
	if [ -d "${HOME}/.steam/steam" ]; then
		export STEAM_COMPAT_CLIENT_INSTALL_PATH="${HOME}/.steam/steam"
	elif [ -d "${HOME}/.local/share/Steam" ]; then
		export STEAM_COMPAT_CLIENT_INSTALL_PATH="${HOME}/.local/share/Steam"
	fi
fi
