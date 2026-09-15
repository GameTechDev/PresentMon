#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Add the invoking user to group 'input' for keyboard evdev (--capture-hotkey).
set -euo pipefail

if [[ "$(id -u)" -ne 0 ]]; then
	echo "Run with sudo: sudo $0" >&2
	exit 1
fi

test_user="${SUDO_USER:-}"
if [[ -z "${test_user}" ]]; then
	echo "SUDO_USER unset; run as: sudo $0 (from a user login shell)" >&2
	exit 1
fi

if ! getent group input >/dev/null; then
	groupadd --system input 2>/dev/null || groupadd input
fi

if id -nG "${test_user}" | tr ' ' '\n' | grep -qx input; then
	echo "User ${test_user} is already in group input"
else
	usermod -aG input "${test_user}"
	echo "Added ${test_user} to group input (log out and back in, or run 'newgrp input', for --capture-hotkey)"
fi

readable=0
shopt -s nullglob
for node in /dev/input/event*; do
	if sudo -u "${test_user}" test -r "${node}"; then
		readable=1
		break
	fi
done

if [[ "${readable}" -eq 1 ]]; then
	echo "OK: user ${test_user} can read /dev/input event nodes"
else
	echo "WARN: ${test_user} still cannot read keyboard evdev nodes (re-login may be required)" >&2
	exit 1
fi
