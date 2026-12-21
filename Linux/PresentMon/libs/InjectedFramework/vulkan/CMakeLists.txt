# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

find_package(Vulkan REQUIRED)

# Vulkan layer runtime and adapter host (pmon::lin::vlay), not a module: intercept table and resolvers, detours,
# and the adapter registry that fans native hooks out to the module adapters (module/vulkan of Overlay, Inspection,
# and Measurement PresentProvider). Linked into the shared layer module, so it is PIC with hidden visibility; only
# the layer shim exports symbols.
#
# Two kinds of intercept rows, neither of which edits this list: the core owns the rows in src/InterceptTable.cpp for
# the routing and identity detours it always needs (src/detours/*.cpp), and the registry owns an observe row for each
# command an adapter observes through HookSet::Before/After (VulkanLayerCore/Observe.h).
add_library(pmon_vulkan_layer_core STATIC
  src/CoreEvents.cpp
  src/CoreState.cpp
  src/DeviceRouteTable.cpp
  src/EditBuilders.cpp
  src/AdapterVulkan.cpp
  src/InterceptTable.cpp
  src/LayerDescribe.cpp
  src/AdapterRegistry.cpp
  src/LayerLookup.cpp
  src/LayerResolvers.cpp
  src/ModuleRegistry.cpp
  src/PresentContext.cpp
)
# One file per core intercepted area, globbed so adding a core detour touches only a detour file and its row in
# src/InterceptTable.cpp.
file(GLOB pmon_vulkan_layer_core_detours CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/detours/*.cpp")
target_sources(pmon_vulkan_layer_core PRIVATE ${pmon_vulkan_layer_core_detours})
target_include_directories(pmon_vulkan_layer_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_vulkan_layer_core PUBLIC
  pmon_injected_framework
  pmon_common_utilities
  pmon_vulkan_utility
  spdlog::spdlog
  Vulkan::Vulkan
)
target_compile_definitions(pmon_vulkan_layer_core PRIVATE _GNU_SOURCE)
target_compile_options(pmon_vulkan_layer_core PRIVATE -fvisibility=hidden)
set_target_properties(pmon_vulkan_layer_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_subdirectory(session)
