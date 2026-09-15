# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

find_package(Vulkan REQUIRED)

set(PMON_VK_LAYER_DIR "${CMAKE_BINARY_DIR}/vklayer")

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

add_custom_command(TARGET pmon_vulkan_layer POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_SOURCE_DIR}/VkLayer_PresentMon.json
    "${PMON_VK_LAYER_DIR}/VkLayer_PresentMon.json"
  COMMAND ${CMAKE_COMMAND} -E rm -f
    "${CMAKE_BINARY_DIR}/libpmon_vulkan_layer.so"
    "${CMAKE_BINARY_DIR}/VkLayer_PresentMon.json"
  COMMENT "Install Vulkan layer under vklayer/ and remove stale build-root copies"
)
