#!/usr/bin/env bash
# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Unattended Vulkan benchmark for presentmon integration / manual validation.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=scripts/validation-targets-env.sh
source "${root}/scripts/validation-targets-env.sh"
bin="${GRAVITYMARK_DIR}/bin"
cd "${bin}"

exec ./GravityMark.x64 \
	-vk -width 640 -height 360 -fullscreen 0 -fulldesktop 0 -vsync 0 \
	-temporal 1 -raster 0 -meshlet 0 -raytracing 0 \
	-fps 0 -info 0 -sensors 0 \
	-benchmark 1 -close 1 -count 1 -asteroids 1000
