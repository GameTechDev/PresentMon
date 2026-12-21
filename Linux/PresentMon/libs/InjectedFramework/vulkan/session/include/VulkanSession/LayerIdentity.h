// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

namespace pmon::lin::vlay::ses {
/// Loader-visible name of the single PresentMon Vulkan layer (manifest `layer.name`; `VK_INSTANCE_LAYERS` entry).
inline constexpr const char* kLayerName = "VK_LAYER_PMON_present";
/// Manifest file name inside the Vulkan runtime directory.
inline constexpr const char* kManifestFileName = "VkLayer_PresentMon.json";
/// Shared object the manifest names in `library_path`; it lives in the same directory as the manifest.
inline constexpr const char* kLibraryFileName = "libpmon_vulkan_layer.so";
/// Directory under the presentmon executable that holds the Vulkan runtime by default.
inline constexpr const char* kDefaultRuntimeSubdir = "vklayer";
} // namespace pmon::lin::vlay::ses
