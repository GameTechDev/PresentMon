# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

find_package(Vulkan REQUIRED)

add_library(pmon_provider_vulkan_present STATIC
  src/PresentLayer.cpp
  src/LayerLog.cpp
  src/VulkanPresentHostProvider.cpp
)
target_link_libraries(pmon_provider_vulkan_present PUBLIC
  pmon_vulkan_layer_host
  pmon_msr_core
  pmon_common_utilities
  spdlog::spdlog
  Vulkan::Vulkan)
target_link_libraries(pmon_provider_vulkan_present PRIVATE pmon_msr_internal)
target_compile_definitions(pmon_provider_vulkan_present PRIVATE _GNU_SOURCE)
target_compile_options(pmon_provider_vulkan_present PRIVATE -fvisibility=hidden)
set_target_properties(pmon_provider_vulkan_present PROPERTIES POSITION_INDEPENDENT_CODE ON)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_vulkan_present)
# Special case (see Measurement/CMakeLists.txt): link present host into pmon_msr_core so
# StreamCoordinator and other providers resolve VulkanPresentHostProvider without relying
# on add_subdirectory order.
target_link_libraries(pmon_msr_core PRIVATE pmon_provider_vulkan_present)
