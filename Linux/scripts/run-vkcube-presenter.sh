#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Minimal Vulkan presenter for presentmon integration / manual validation (vulkan-tools).
set -euo pipefail

if command -v vkcube >/dev/null 2>&1; then
	exec vkcube
fi
if command -v vkcube-wayland >/dev/null 2>&1; then
	exec vkcube-wayland
fi

echo "error: install vulkan-tools (vkcube or vkcube-wayland not on PATH)" >&2
exit 127
