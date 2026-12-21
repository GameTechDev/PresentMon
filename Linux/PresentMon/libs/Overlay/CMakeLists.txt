# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# In-process performance overlay and its presenter-side recorder. Sources are flat under include/ and src/; the
# split into targets follows link rules:
# - pmon_overlay_proto    (pmon::lin::ovl) Overlay channel wire records; Ipc only
# - pmon_overlay_session  (pmon::lin::ovl) API-neutral injected framework half: store replica, channel client, panel
#                                          components, metric series store; injected framework runtime + pmon_ui
# - pmon_injected_module_overlay_vulkan (pmon::lin::ovl::vk) Vulkan adapter (owns the session) and renderer for its UI frames
# - pmon_overlay_recorder (pmon::lin::ovl) presenter-side recorder facade and Overlay channel handler; links
#                                          Aggregation and Measurement (pmon_msr_core); never injected
# Injected targets never link Measurement; only shared/VulkanLayer (composition root) composes both sides.

add_subdirectory(module/ui)

# Header-only: the wire records are inline in OverlayProto.h.
add_library(pmon_overlay_proto INTERFACE)
target_include_directories(pmon_overlay_proto INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_overlay_proto INTERFACE pmon_ipc pmon_common_utilities)

add_library(pmon_overlay_session STATIC
  src/OverlayChannelClient.cpp
  src/OverlaySession.cpp
  src/SeriesStore.cpp
)
target_include_directories(pmon_overlay_session PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_overlay_session PUBLIC pmon_overlay_proto pmon_injected_framework pmon_ui)
target_compile_options(pmon_overlay_session PRIVATE -fvisibility=hidden)
set_target_properties(pmon_overlay_session PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Overlay Vulkan module: built by the injected module helper (cmake/PmonInjectedModule.cmake); only the layer's
# composition root includes VulkanOverlayAdapter.h.
pmon_add_injected_module(overlay API vulkan
  SOURCES
    module/vulkan/DeviceOverlay.cpp
    module/vulkan/SwapchainOverlay.cpp
    module/vulkan/VulkanHelpers.cpp
    module/vulkan/VulkanOverlayAdapter.cpp
  LINK pmon_overlay_session pmon_imgui
)

add_library(pmon_overlay_recorder STATIC
  src/OverlayChannelHandler.cpp
  src/OverlayRecorder.cpp
)
target_include_directories(pmon_overlay_recorder PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_overlay_recorder PUBLIC
  pmon_overlay_proto
  pmon_aggregation
  pmon_msr_core
  pmon_ipc
  pmon_common_utilities
)
target_link_libraries(pmon_overlay_recorder PRIVATE spdlog::spdlog)
target_compile_options(pmon_overlay_recorder PRIVATE -fvisibility=hidden)
set_target_properties(pmon_overlay_recorder PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Private handler header (src/OverlayChannelHandler.h) for unit tests.
add_library(pmon_overlay_recorder_internal INTERFACE)
target_include_directories(pmon_overlay_recorder_internal INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_EXECUTABLE)
  add_test(
    NAME Overlay.SpirvUpToDate
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/generate-presentbench2-spirv.py" --check
      --input PresentMon/libs/Overlay/module/vulkan/OverlayShaders.h
      --output PresentMon/libs/Overlay/module/vulkan/OverlayShadersSpirv.h
      --namespace pmon::lin::ovl::vk::shaders
      --description "PresentMon overlay ImDrawData shaders"
  )
  set_tests_properties(Overlay.SpirvUpToDate PROPERTIES LABELS "unit")
endif()
