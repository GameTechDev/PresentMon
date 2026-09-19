# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

find_package(Vulkan REQUIRED)

set(PMON_VK_LAYER_DIR "${CMAKE_BINARY_DIR}/vklayer")
set(PMON_VK_LAYER_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/VkLayer_PresentMon.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PMON_VK_LAYER_MANIFEST}")

file(MAKE_DIRECTORY "${PMON_VK_LAYER_DIR}")
configure_file(
  "${PMON_VK_LAYER_MANIFEST}"
  "${PMON_VK_LAYER_DIR}/VkLayer_PresentMon.json"
  COPYONLY
)
file(REMOVE
  "${CMAKE_BINARY_DIR}/libpmon_vulkan_layer.so"
  "${CMAKE_BINARY_DIR}/VkLayer_PresentMon.json"
)

add_library(pmon_vulkan_layer SHARED
  src/LayerShim.cpp
)
target_link_libraries(pmon_vulkan_layer PRIVATE
  pmon_provider_vulkan_present
  pmon_msr_internal
  pmon_common_utilities
  Vulkan::Vulkan
)
target_compile_definitions(pmon_vulkan_layer PRIVATE _GNU_SOURCE)
target_link_options(pmon_vulkan_layer PRIVATE
  "-Wl,-rpath,$ORIGIN"
  "-Wl,--exclude-libs,ALL"
)

set_target_properties(pmon_vulkan_layer PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY "${PMON_VK_LAYER_DIR}"
  RUNTIME_OUTPUT_DIRECTORY "${PMON_VK_LAYER_DIR}"
  ARCHIVE_OUTPUT_DIRECTORY "${PMON_VK_LAYER_DIR}"
)
