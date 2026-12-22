#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# presentmon release package installer (portable default, optional /opt install).
set -euo pipefail

readonly INSTALL_ROOT="/opt/presentmon"
readonly PATH_LINK="/usr/local/bin/presentmon"

usage() {
	cat <<'EOF'
Usage: install.sh [options]

Interactive by default. Options (non-interactive):
  --yes              Accept defaults without prompting
  --portable         Portable / run-in-place (default)
  --install          Install to /opt/presentmon/ (replaces any existing install)
  --path             Add presentmon to PATH via /usr/local/bin/presentmon (implies --install)
  --no-path          Do not add to PATH (default)
  --telemetry        Run RAPL permissions setup if available (default)
  --no-telemetry     Skip telemetry setup
  --hotkey           Add user to 'input' group for --capture-hotkey (default)
  --no-hotkey        Skip capture-hotkey permissions setup
  -h, --help         Show this help

Uninstall after /opt install: sudo /opt/presentmon/uninstall.sh
EOF
}

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${script_dir}"

full_version=""
if [[ -f BUILD_INFO.json ]]; then
	full_version="$(python3 -c "import json; print(json.load(open('BUILD_INFO.json'))['fullVersion'])" 2>/dev/null || true)"
fi
if [[ -z "${full_version}" ]]; then
	base="$(basename "${script_dir}")"
	if [[ "${base}" == presentmon-* ]]; then
		full_version="${base#presentmon-}"
	else
		full_version="unknown"
	fi
fi

mode_portable=1
add_path=0
run_telemetry=1
run_hotkey=1
assume_yes=0

while [[ $# -gt 0 ]]; do
	case "$1" in
	--yes) assume_yes=1; shift ;;
	--portable) mode_portable=1; shift ;;
	--install) mode_portable=0; shift ;;
	--path) mode_portable=0; add_path=1; shift ;;
	--no-path) add_path=0; shift ;;
	--telemetry) run_telemetry=1; shift ;;
	--no-telemetry) run_telemetry=0; shift ;;
	--hotkey) run_hotkey=1; shift ;;
	--no-hotkey) run_hotkey=0; shift ;;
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

# glibc preflight: runs before any prompt or filesystem change. The baseline is the one-line MIN_GLIBC file that the
# deploy writes into the package (MAJOR.MINOR). Pure bash and standard tools only (no python, awk, or sed): a damaged
# MIN_GLIBC refuses the install; only a package without MIN_GLIBC (a development copy) skips the check.

check_glibc() {
	# A dangling symlink is a damaged package, not an absent file: it falls through to the unreadable refusal below.
	if [[ ! -e MIN_GLIBC && ! -L MIN_GLIBC ]]; then
		echo "install: WARNING: no MIN_GLIBC in this package; skipping the glibc check" >&2
		return 0
	fi
	if [[ ! -f MIN_GLIBC || ! -r MIN_GLIBC ]]; then
		echo "install: MIN_GLIBC cannot be read; refusing to install (damaged package)" >&2
		exit 1
	fi
	local baseline=""
	baseline="$(cat -- MIN_GLIBC)" || {
		echo "install: MIN_GLIBC cannot be read; refusing to install (damaged package)" >&2
		exit 1
	}
	# The whole content (trailing newlines stripped, nothing else trimmed) must be exactly MAJOR.MINOR.
	if [[ ! "${baseline}" =~ ^[0-9]+\.[0-9]+$ ]]; then
		echo "install: MIN_GLIBC records a malformed glibc version '${baseline}' (expected MAJOR.MINOR); refusing to install" >&2
		exit 1
	fi
	local host_raw=""
	host_raw="$(getconf GNU_LIBC_VERSION 2>/dev/null)" || host_raw=""
	if [[ ! "${host_raw}" =~ ^glibc\ ([0-9]+)\.([0-9]+) ]]; then
		echo "install: a glibc-based Linux distribution is required (could not determine the host glibc version)" >&2
		exit 1
	fi
	local host_major="${BASH_REMATCH[1]}" host_minor="${BASH_REMATCH[2]}"
	local host="${host_major}.${host_minor}"
	[[ "${baseline}" =~ ^([0-9]+)\.([0-9]+)$ ]]
	local base_major="${BASH_REMATCH[1]}" base_minor="${BASH_REMATCH[2]}"
	# Base-10 arithmetic: a leading zero must not be read as octal.
	if (( 10#${host_major} < 10#${base_major} || (10#${host_major} == 10#${base_major} && 10#${host_minor} < 10#${base_minor}) )); then
		echo "install: this package requires glibc ${baseline} or newer; this host has glibc ${host}" >&2
		exit 1
	fi
}

check_glibc

prompt_yes_no() {
	local prompt="$1"
	local default_yes="$2"
	local reply=""
	if [[ "${assume_yes}" -eq 1 ]]; then
		[[ "${default_yes}" -eq 1 ]]
		return
	fi
	if [[ "${default_yes}" -eq 1 ]]; then
		read -r -p "${prompt} [Y/n]: " reply
		reply="${reply:-Y}"
	else
		read -r -p "${prompt} [y/N]: " reply
		reply="${reply:-N}"
	fi
	[[ "${reply}" =~ ^[Yy] ]]
}

if [[ "${assume_yes}" -eq 0 ]]; then
	if prompt_yes_no "Install to ${INSTALL_ROOT}/ (replaces existing; requires sudo)? presentmon can be run as a portable application from this location if you choose No." 0; then
		mode_portable=0
	else
		mode_portable=1
	fi
fi

if [[ "${mode_portable}" -eq 1 ]]; then
	echo "Portable mode: run presentmon from:"
	echo "  cd ${script_dir}"
	echo "  ./presentmon --summary --outname ./run -- /path/to/vulkan-app --args"
else
	echo "Installing to ${INSTALL_ROOT}/ (version ${full_version}) ..."
	if [[ -d "${INSTALL_ROOT}" ]]; then
		echo "Replacing previous install under ${INSTALL_ROOT}."
	fi
	sudo rm -rf "${INSTALL_ROOT}"
	sudo mkdir -p "${INSTALL_ROOT}"
	sudo cp -a "${script_dir}/presentmon" "${INSTALL_ROOT}/"
	if [[ -f "${script_dir}/presentbench2" ]]; then
		sudo cp -a "${script_dir}/presentbench2" "${INSTALL_ROOT}/"
	fi
	sudo cp -a "${script_dir}/vklayer" "${INSTALL_ROOT}/"
	for f in QUICKSTART.md USER_GUIDE.md MIN_GLIBC BUILD_INFO.json manifest.txt SHA256SUMS install.sh uninstall.sh; do
		if [[ -f "${script_dir}/${f}" ]]; then
			sudo cp -a "${script_dir}/${f}" "${INSTALL_ROOT}/"
		fi
	done
	if [[ -d "${script_dir}/extras" ]]; then
		sudo cp -a "${script_dir}/extras" "${INSTALL_ROOT}/"
	fi
	printf '%s\n' "${full_version}" | sudo tee "${INSTALL_ROOT}/.installed-version" >/dev/null
	sudo chmod 644 "${INSTALL_ROOT}/.installed-version"
	echo "Installed to ${INSTALL_ROOT} (${full_version})"
	script_dir="${INSTALL_ROOT}"
fi

if [[ "${mode_portable}" -eq 0 ]]; then
	if [[ "${assume_yes}" -eq 0 ]]; then
		if prompt_yes_no "Add presentmon to your PATH (symlink ${PATH_LINK} -> ${INSTALL_ROOT}/presentmon)?" 0; then
			add_path=1
		fi
	fi
	if [[ "${add_path}" -eq 1 ]]; then
		sudo ln -sf "${INSTALL_ROOT}/presentmon" "${PATH_LINK}"
		echo "Symlinked ${PATH_LINK} (presentmon is on PATH if /usr/local/bin is in your PATH)"
	fi
fi

if [[ "${assume_yes}" -eq 0 ]]; then
	if prompt_yes_no "Run optional Intel RAPL (cpu_power) permissions setup?" 1; then
		run_telemetry=1
	else
		run_telemetry=0
	fi
fi

if [[ "${assume_yes}" -eq 0 ]]; then
	if prompt_yes_no "Add your user to group 'input' for --capture-hotkey (requires sudo)?" 1; then
		run_hotkey=1
	else
		run_hotkey=0
	fi
fi

if [[ "${run_hotkey}" -eq 1 ]]; then
	hotkey_script="${script_dir}/extras/hotkey/install-input-group-permissions.sh"
	if [[ ! -x "${hotkey_script}" ]]; then
		hotkey_script="${script_dir}/../scripts/install-input-group-permissions.sh"
	fi
	if [[ -x "${hotkey_script}" ]]; then
		echo "Running capture-hotkey permissions setup (sudo) ..."
		sudo "${hotkey_script}" || echo "WARN: capture-hotkey setup failed (use --capture-signals or fix input group)" >&2
	else
		echo "Skipping capture-hotkey setup (no bundled script)."
	fi
fi

if [[ "${run_telemetry}" -eq 1 ]]; then
	rapl_script="${script_dir}/extras/telemetry/install-powercap-rapl-permissions.sh"
	if [[ -x "${rapl_script}" ]] && [[ -d /sys/class/powercap/intel-rapl ]]; then
		echo "Running telemetry setup (sudo) ..."
		sudo "${rapl_script}"
	else
		echo "Skipping telemetry setup (no bundled script or no Intel RAPL sysfs)."
	fi
fi

echo "Done. See USER_GUIDE.md for capture examples."
