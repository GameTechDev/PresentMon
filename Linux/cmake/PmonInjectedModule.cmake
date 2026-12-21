# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Injected framework Vulkan module helper. A module is a directory with module/vulkan/ sources and one call from its own
# CMakeLists.txt:
#
#   pmon_add_injected_module(<name> API vulkan SOURCES <files...> [LINK <targets...>])
#
# Creates the static library pmon_injected_module_<name>_vulkan (alias PresentMon::injected_module_<name>_vulkan) with
# the PUBLIC include directory module/vulkan, links pmon_vulkan_layer_core, pmon_injected_framework and Vulkan::Vulkan
# (plus LINK), applies pmon_warning_flags, and appends the target to PMON_INJECTED_MODULES_VULKAN. shared/VulkanLayer
# links that list whole-archive, so each module's registrar (VulkanLayerCore/ModuleRegistry.h) runs when the layer loads.
# No shared file lists a module: the helper is the whole per-module wiring.

set_property(GLOBAL PROPERTY PMON_INJECTED_MODULES_VULKAN "")

function(pmon_add_injected_module name)
  cmake_parse_arguments(PMON_MODULE "" "API" "SOURCES;LINK" ${ARGN})
  if(PMON_MODULE_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "pmon_add_injected_module(${name}): unexpected arguments: ${PMON_MODULE_UNPARSED_ARGUMENTS}")
  endif()
  if(NOT PMON_MODULE_API STREQUAL "vulkan")
    message(FATAL_ERROR "pmon_add_injected_module(${name}): API must be vulkan (got '${PMON_MODULE_API}')")
  endif()
  if(NOT PMON_MODULE_SOURCES)
    message(FATAL_ERROR "pmon_add_injected_module(${name}): SOURCES is required")
  endif()

  find_package(Vulkan REQUIRED)
  set(target "pmon_injected_module_${name}_vulkan")
  add_library(${target} STATIC ${PMON_MODULE_SOURCES})
  # Private to the layer: only shared/VulkanLayer (the composition root) includes the module's adapter header.
  target_include_directories(${target} PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/module/vulkan>
  )
  target_link_libraries(${target} PUBLIC
    pmon_vulkan_layer_core
    pmon_injected_framework
    Vulkan::Vulkan
    ${PMON_MODULE_LINK}
  )
  target_link_libraries(${target} PRIVATE pmon_warning_flags)
  target_compile_definitions(${target} PRIVATE _GNU_SOURCE)
  target_compile_options(${target} PRIVATE -fvisibility=hidden)
  set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)

  add_library(PresentMon::injected_module_${name}_vulkan ALIAS ${target})
  set_property(GLOBAL APPEND PROPERTY PMON_INJECTED_MODULES_VULKAN ${target})
endfunction()
