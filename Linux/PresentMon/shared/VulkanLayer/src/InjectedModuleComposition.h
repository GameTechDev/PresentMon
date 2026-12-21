// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

namespace pmon::lin::vlay {
/// Composition root of libpmon_vulkan_layer: creates the process injected framework runtime and installs the modules requested by
/// PMON_MODULES (static module table; row order is hook order) into the Vulkan core exactly once. Cheap after
/// the first call; every exported loader entry point calls it before dispatching.
void EnsureInjectedModulesComposed();
} // namespace pmon::lin::vlay
