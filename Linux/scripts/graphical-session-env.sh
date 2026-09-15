#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Source before graphical Vulkan apps or integration tests from SSH / a non-graphical shell.
# Discovers the logged-in user's graphical session (Wayland or X11) via loginctl and runtime sockets.

set -euo pipefail

uid="$(id -u)"
username="$(id -un)"

# PAM may not set XDG_RUNTIME_DIR in SSH; use this user's systemd user runtime when present.
if [[ -z "${XDG_RUNTIME_DIR:-}" || ! -d "${XDG_RUNTIME_DIR}" ]]; then
	if [[ -d "/run/user/${uid}" ]]; then
		export XDG_RUNTIME_DIR="/run/user/${uid}"
	fi
fi

# Score active loginctl sessions for this user; prefer local Wayland/X11 on a seat.
pick_loginctl_session_id() {
	if ! command -v loginctl >/dev/null 2>&1; then
		return 0
	fi

	local best_id="" best_score=-1
	local sid _uid _user seat _leader class _tty _idle _since
	while read -r sid _uid _user seat _leader class _tty _idle _since; do
		[[ -z "${sid}" ]] && continue
		[[ "${_uid}" != "${uid}" ]] && continue

		local type active state remote
		type="$(loginctl show-session "${sid}" -p Type --value 2>/dev/null || true)"
		active="$(loginctl show-session "${sid}" -p Active --value 2>/dev/null || true)"
		state="$(loginctl show-session "${sid}" -p State --value 2>/dev/null || true)"
		remote="$(loginctl show-session "${sid}" -p Remote --value 2>/dev/null || true)"

		[[ "${active}" != "yes" || "${state}" != "active" ]] && continue
		[[ "${type}" != "wayland" && "${type}" != "x11" ]] && continue

		local score=0
		if [[ "${type}" == "wayland" ]]; then
			score=$((score + 100))
		else
			score=$((score + 90))
		fi
		if [[ "${remote}" == "no" ]]; then
			score=$((score + 50))
		fi
		if [[ -n "${seat}" && "${seat}" != "-" ]]; then
			score=$((score + 25))
		fi

		if ((score > best_score)); then
			best_score=${score}
			best_id=${sid}
		fi
	done < <(loginctl list-sessions --no-legend 2>/dev/null || true)

	if [[ -n "${best_id}" ]]; then
		printf '%s' "${best_id}"
	fi
}

apply_loginctl_display() {
	local session_id="$1"
	local display
	display="$(loginctl show-session "${session_id}" -p Display --value 2>/dev/null || true)"
	[[ -z "${display}" ]] && return 0

	if [[ "${display}" == wayland-* ]]; then
		export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-${display}}"
	elif [[ "${display}" == :* ]]; then
		export DISPLAY="${DISPLAY:-${display}}"
	fi
}

# First wayland-N socket in this user's runtime dir (sorted numerically).
discover_wayland_display() {
	[[ -n "${WAYLAND_DISPLAY:-}" ]] && return 0
	[[ -z "${XDG_RUNTIME_DIR:-}" || ! -d "${XDG_RUNTIME_DIR}" ]] && return 0

	local sock name
	for sock in "${XDG_RUNTIME_DIR}"/wayland-[0-9]*; do
		[[ -S "${sock}" ]] || continue
		name="$(basename "${sock}")"
		export WAYLAND_DISPLAY="${name}"
		return 0
	done
}

# Lowest numbered X11 socket owned by the current user (typical Xwayland :0 on GNOME).
discover_x11_display() {
	[[ -n "${DISPLAY:-}" ]] && return 0

	local entry num
	for entry in /tmp/.X11-unix/X[0-9]*; do
		[[ -S "${entry}" ]] || continue
		if [[ "$(stat -c '%u' "${entry}" 2>/dev/null || echo '')" != "${uid}" ]]; then
			continue
		fi
		num="${entry##*/X}"
		export DISPLAY=":${num}"
		return 0
	done
}

discover_xauthority() {
	[[ -n "${XAUTHORITY:-}" ]] && return 0
	[[ -z "${XDG_RUNTIME_DIR:-}" || ! -d "${XDG_RUNTIME_DIR}" ]] && return 0

	local auth
	for auth in "${XDG_RUNTIME_DIR}"/.mutter-Xwaylandauth.* "${XDG_RUNTIME_DIR}"/.Xauthority; do
		if [[ -e "${auth}" ]]; then
			export XAUTHORITY="${auth}"
			return 0
		fi
	done
}

if session_id="$(pick_loginctl_session_id)"; [[ -n "${session_id}" ]]; then
	apply_loginctl_display "${session_id}"
fi

discover_wayland_display
discover_x11_display
discover_xauthority

if [[ -z "${XDG_RUNTIME_DIR:-}" || ! -d "${XDG_RUNTIME_DIR}" ]]; then
	:
elif [[ -S "${XDG_RUNTIME_DIR}/bus" ]]; then
	export DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS:-unix:path=${XDG_RUNTIME_DIR}/bus}"
fi
