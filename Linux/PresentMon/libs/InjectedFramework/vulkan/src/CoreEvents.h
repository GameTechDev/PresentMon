// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "CoreState.h"

#include <VulkanLayerCore/EditBuilders.h>

#include <span>

namespace pmon::lin::vlay {
/// Logs each edit request as `edit.applied` (debug; deduplicated requests included) or `edit.conflict` (warn),
/// tagged with the hook that collected it.
void LogEditRecords(std::span<const EditRecord> records, const char* hook);
/// Logs `surface.destroyed` for `retired`; `leaked` marks a swapchain still alive when its device was destroyed.
void LogSurfaceDestroyed(const RetiredSwapchain& retired, bool leaked);
} // namespace pmon::lin::vlay
