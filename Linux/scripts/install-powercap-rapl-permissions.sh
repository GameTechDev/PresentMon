#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Install udev rule and sysfs permissions for Intel RAPL energy_uj (PresentMon and similar tools).
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "${script_dir}/.." && pwd)"
rule_src="${script_dir}/99-powercap-intel-rapl.rules"
if [[ ! -f "${rule_src}" ]]; then
	rule_src="${root}/scripts/udev/99-powercap-intel-rapl.rules"
fi
if [[ ! -f "${rule_src}" ]]; then
	echo "Missing udev rules file next to ${BASH_SOURCE[0]} or under scripts/udev/" >&2
	exit 1
fi
rule_dst="/etc/udev/rules.d/99-powercap-intel-rapl.rules"

if [[ "$(id -u)" -ne 0 ]]; then
	echo "Run with sudo: sudo $0" >&2
	exit 1
fi

if ! getent group powercap >/dev/null; then
	groupadd --system powercap
fi

test_user="${SUDO_USER:-}"
if [[ -n "${test_user}" ]] && ! id -nG "${test_user}" | tr ' ' '\n' | grep -qx powercap; then
	usermod -aG powercap "${test_user}"
	echo "Added ${test_user} to group powercap (re-login or reboot if old sessions lack the group)"
fi

install -Dm644 "${rule_src}" "${rule_dst}"

for f in /sys/class/powercap/intel-rapl/intel-rapl:* /sys/class/powercap/intel-rapl/intel-rapl:*/intel-rapl:*; do
	if [[ -e "${f}/energy_uj" ]]; then
		chgrp powercap "${f}/energy_uj" 2>/dev/null || true
		chmod 0644 "${f}/energy_uj"
	fi
done

udevadm control --reload-rules
udevadm trigger --subsystem-match=powercap

echo "Installed ${rule_dst}"
ls -la /sys/class/powercap/intel-rapl/intel-rapl:0/energy_uj

if [[ -n "${test_user}" ]]; then
	if sudo -u "${test_user}" test -r /sys/class/powercap/intel-rapl/intel-rapl:0/energy_uj; then
		echo "OK: user ${test_user} can read package RAPL energy_uj"
	else
		echo "WARN: ${test_user} still cannot read energy_uj" >&2
		exit 1
	fi
fi
