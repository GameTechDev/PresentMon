# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_vulkan_layer_host STATIC
  src/VulkanEventTransport.cpp
  src/VulkanCaptureHost.cpp
)
target_include_directories(pmon_vulkan_layer_host PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_compile_definitions(pmon_vulkan_layer_host PRIVATE _GNU_SOURCE)
target_link_libraries(pmon_vulkan_layer_host PUBLIC pmon_common_utilities spdlog::spdlog)
set_target_properties(pmon_vulkan_layer_host PROPERTIES POSITION_INDEPENDENT_CODE ON)
