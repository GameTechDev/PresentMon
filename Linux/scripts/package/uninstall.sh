#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Remove presentmon installed under /opt/presentmon (does not revert RAPL/udev telemetry).
set -euo pipefail

readonly INSTALL_ROOT="/opt/presentmon"
readonly PATH_LINK="/usr/local/bin/presentmon"

usage() {
	cat <<'EOF'
Usage: uninstall.sh [options]

Removes /opt/presentmon and /usr/local/bin/presentmon when that symlink targets the install.

Options:
  --yes    Do not prompt for confirmation
  -h, --help
EOF
}

assume_yes=0
while [[ $# -gt 0 ]]; do
	case "$1" in
	--yes) assume_yes=1; shift ;;
	-h | --help)
		usage
		exit 0
		;;
	*)
		echo "Unknown option: $1" >&2
		usage >&2
		exit 2
		;;
	esac
done

if [[ ! -e "${INSTALL_ROOT}/presentmon" ]]; then
	echo "No presentmon install found at ${INSTALL_ROOT}." >&2
	exit 1
fi

if [[ "${assume_yes}" -eq 0 ]]; then
	read -r -p "Remove ${INSTALL_ROOT} and presentmon PATH symlink (if present)? [y/N]: " reply
	reply="${reply:-N}"
	if [[ ! "${reply}" =~ ^[Yy] ]]; then
		echo "Cancelled."
		exit 0
	fi
fi

if [[ -L "${PATH_LINK}" ]]; then
	link_target="$(readlink -f "${PATH_LINK}" 2>/dev/null || true)"
	install_binary="$(readlink -f "${INSTALL_ROOT}/presentmon" 2>/dev/null || true)"
	if [[ -n "${link_target}" && "${link_target}" == "${install_binary}" ]]; then
		sudo rm -f "${PATH_LINK}"
		echo "Removed ${PATH_LINK}"
	fi
fi

sudo rm -rf "${INSTALL_ROOT}"
echo "Removed ${INSTALL_ROOT}"
echo "Note: Intel RAPL telemetry permissions (if configured) were not changed."
