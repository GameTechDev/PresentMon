# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# API-neutral present measurement:
# - pmon_present_proto    (pmon::lin::msr::present)  Frame channel payloads; shared by recorder and every injected framework present module
# - pmon_provider_present (pmon::lin::msr::present)  recorder Frame channel handler, presenter arbiter, present provider
# - pmon_injected_module_present_vulkan (pmon::lin::msr::present::vk)  injected framework Vulkan present adapter (Frame channel emission)
add_library(pmon_present_proto INTERFACE)
target_include_directories(pmon_present_proto INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_present_proto INTERFACE pmon_ipc)

add_library(pmon_provider_present STATIC
  src/FrameChannelHandler.cpp
  src/PresenterArbiter.cpp
  src/PresentRecorderProvider.cpp
)
target_include_directories(pmon_provider_present PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_provider_present PUBLIC
  pmon_present_proto
  pmon_ipc
  pmon_msr_core
  pmon_common_utilities
  spdlog::spdlog)
target_link_libraries(pmon_provider_present PRIVATE pmon_msr_internal pmon_framework_environment)
target_compile_definitions(pmon_provider_present PRIVATE _GNU_SOURCE)
target_compile_options(pmon_provider_present PRIVATE -fvisibility=hidden)
set_target_properties(pmon_provider_present PROPERTIES POSITION_INDEPENDENT_CODE ON)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_present)
# Special case (see Measurement/CMakeLists.txt): link the present provider into pmon_msr_core so
# StreamCoordinator resolves PresentRecorderProvider without relying on add_subdirectory order.
target_link_libraries(pmon_msr_core PRIVATE pmon_provider_present)

# Vulkan adapter of the present module (pmon::lin::msr::present::vk): an IVulkanAdapter that classifies VkResult,
# maps handles, and emits Frame-channel payloads through the injected framework. Built by the injected module helper
# (cmake/PmonInjectedModule.cmake) and linked into every injected framework shared object of the Vulkan layer (never
# into presentmon).
pmon_add_injected_module(present API vulkan
  SOURCES module/vulkan/VulkanPresentAdapter.cpp
  LINK pmon_present_proto
)
