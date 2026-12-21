// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/AdapterRegistry.h>

#include <InjectedFramework/Framework.h>

namespace pmon::lin::vlay {
/// Composes the registered Vulkan modules (VulkanLayerCore/ModuleRegistry.h) for `runtime`'s requested modules: returns
/// each enabled module's Vulkan adapter in registry order (VulkanModuleInfo::order is hook order), preceded by the
/// runtime housekeeping adapter when any module is enabled, and reports every registered module plus unimplemented
/// requested tokens (logged at warn).
[[nodiscard]] InjectedModuleComposition ComposeVulkanAdapters(ifr::Framework& runtime);
} // namespace pmon::lin::vlay
