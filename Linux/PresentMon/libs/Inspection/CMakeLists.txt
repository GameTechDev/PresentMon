# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Present-correlated inspection, split by link rules:
# - pmon_inspection_recorder   (pmon::lin::insp)     Inspection channel handler, memfd mapping, PNG encoding; recorder only
# - pmon_injected_module_inspection_vulkan (pmon::lin::insp::vk) Vulkan surface capture feature; injected framework only
# The injected framework runtime owns the request side (ifr::InspectionPort); the overlay answers UI tree and metrics sections.

add_library(pmon_inspection_recorder STATIC
  src/InspectionChannelHandler.cpp
  src/SurfaceImage.cpp
)
target_include_directories(pmon_inspection_recorder PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_inspection_recorder PUBLIC pmon_ipc)
target_link_libraries(pmon_inspection_recorder PRIVATE pmon_stb spdlog::spdlog)
target_compile_definitions(pmon_inspection_recorder PRIVATE _GNU_SOURCE)
set_target_properties(pmon_inspection_recorder PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Inspection Vulkan module (registers the inspection and inspection-composed tokens): built by the injected module helper
# (cmake/PmonInjectedModule.cmake); only the layer's composition root includes VulkanInspectionAdapter.h.
pmon_add_injected_module(inspection API vulkan
  SOURCES module/vulkan/VulkanInspectionAdapter.cpp
)
