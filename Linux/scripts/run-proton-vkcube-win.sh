#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Windows vkcube.exe under Proton (DXVK/Vulkan) for presentmon direct capture.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/validation-targets-env.sh
source "${root}/scripts/validation-targets-env.sh"

exe="${PMON_VKCUBE_WIN_EXE}"
if [ ! -f "${exe}" ]; then
	echo "run-proton-vkcube-win: missing ${exe} (set PMON_VKCUBE_WIN_EXE or PMON_VALIDATION_TARGETS_DIR)" >&2
	exit 127
fi

if [ -z "${STEAM_COMPAT_CLIENT_INSTALL_PATH:-}" ]; then
	echo "run-proton-vkcube-win: STEAM_COMPAT_CLIENT_INSTALL_PATH not set (install Steam or export it)" >&2
	exit 127
fi

proton=""
for candidate in \
	"${STEAM_COMPAT_CLIENT_INSTALL_PATH}/steamapps/common/Proton - Experimental/proton" \
	"${STEAM_COMPAT_CLIENT_INSTALL_PATH}/steamapps/common/Proton 10.0/proton" \
	"${STEAM_COMPAT_CLIENT_INSTALL_PATH}/steamapps/common/Proton 9.0/proton"; do
	if [ -x "${candidate}" ]; then
		proton="${candidate}"
		break
	fi
done

if [ -z "${proton}" ]; then
	echo "run-proton-vkcube-win: no Proton install under ${STEAM_COMPAT_CLIENT_INSTALL_PATH}/steamapps/common" >&2
	exit 127
fi

export STEAM_COMPAT_DATA_PATH="${PMON_PROTON_PREFIX}"
export STEAM_COMPAT_CLIENT_INSTALL_PATH

mkdir -p "${STEAM_COMPAT_DATA_PATH}"

exec "${proton}" run "${exe}"
