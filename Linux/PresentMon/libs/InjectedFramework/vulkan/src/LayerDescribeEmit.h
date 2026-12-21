// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/AdapterRegistry.h>

namespace pmon::lin::vlay {
/// Logs `framework.describe` (debug: the event is large, so it is off at info) for `registry` and, when given,
/// `device`; `reason` names the trigger
/// ("composition", "device_created").
void EmitLayerDescribe(const AdapterRegistry* registry, const DeviceContext* device, const char* reason);
} // namespace pmon::lin::vlay
