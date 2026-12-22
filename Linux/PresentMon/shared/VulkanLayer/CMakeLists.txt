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

option(PMON_IPC_TEST_IDENTITY_LAYER
  "Also build vklayer-mismatch/: the same layer with a salted build identity (recorder rejects it; test only)" ON)

# Every injected Vulkan module (pmon_add_injected_module, cmake/PmonInjectedModule.cmake), whole-archived so each module's
# registrar runs when the layer loads. Mirrors pmon_msr_registered in Measurement/CMakeLists.txt; adding a module adds
# nothing here.
get_property(PMON_INJECTED_MODULES_VULKAN GLOBAL PROPERTY PMON_INJECTED_MODULES_VULKAN)
list(JOIN PMON_INJECTED_MODULES_VULKAN ";" PMON_INJECTED_MODULES_VULKAN_LIST)
add_library(pmon_vulkan_modules_registered INTERFACE)
target_link_libraries(pmon_vulkan_modules_registered INTERFACE
  "-Wl,--start-group"
  pmon_vulkan_layer_core
  pmon_injected_framework
  "$<LINK_LIBRARY:WHOLE_ARCHIVE,${PMON_INJECTED_MODULES_VULKAN_LIST}>"
  pmon_vulkan_layer_core
  pmon_injected_framework
  "-Wl,--end-group"
)

# Vulkan injected framework module table (InjectedModuleTable.cpp): composes the PMON_MODULES-selected modules into a layer
# composition. A static library so unit tests compose exactly what the shipped layer composes.
add_library(pmon_vulkan_injected_modules STATIC
  src/InjectedModuleTable.cpp
  src/HousekeepingAdapter.cpp
)
target_include_directories(pmon_vulkan_injected_modules PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
)
target_link_libraries(pmon_vulkan_injected_modules PUBLIC
  pmon_vulkan_layer_core
  pmon_injected_framework
  pmon_vulkan_modules_registered
)
target_compile_definitions(pmon_vulkan_injected_modules PRIVATE _GNU_SOURCE)
target_compile_options(pmon_vulkan_injected_modules PRIVATE -fvisibility=hidden)
set_target_properties(pmon_vulkan_injected_modules PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Composition root of the Vulkan injected framework: LayerShim exports the loader entry points, InjectedModuleComposition creates the
# process injected framework runtime and installs the module table's composition into the Vulkan core.
# -z nodelete: the leaked injected framework runtime's I/O thread may outlive vkDestroyInstance, so the module never unloads.
function(pmon_add_vulkan_layer target output_dir)
  add_library(${target} SHARED
    src/LayerShim.cpp
    src/InjectedModuleComposition.cpp
  )
  target_link_libraries(${target} PRIVATE
    pmon_vulkan_injected_modules
    pmon_vulkan_layer_core
    pmon_injected_framework
    pmon_ipc
    pmon_common_utilities
    Vulkan::Vulkan
  )
  target_compile_definitions(${target} PRIVATE _GNU_SOURCE)
  target_compile_options(${target} PRIVATE -fvisibility=hidden)
  target_link_options(${target} PRIVATE
    "-Wl,-rpath,$ORIGIN"
    "-Wl,--exclude-libs,ALL"
    "-Wl,-z,nodelete"
  )
  # Every preset: the layer exports only the Vulkan loader entry points (statically linked C++ runtime symbols stay local).
  target_link_options(${target} PRIVATE
    "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/layer-exports.map"
  )
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/layer-exports.map")
  set_target_properties(${target} PROPERTIES
    OUTPUT_NAME pmon_vulkan_layer
    LIBRARY_OUTPUT_DIRECTORY "${output_dir}"
    RUNTIME_OUTPUT_DIRECTORY "${output_dir}"
    ARCHIVE_OUTPUT_DIRECTORY "${output_dir}"
  )
endfunction()

pmon_add_vulkan_layer(pmon_vulkan_layer "${PMON_VK_LAYER_DIR}")

if(PMON_IPC_TEST_IDENTITY_LAYER)
  set(PMON_VK_MISMATCH_LAYER_DIR "${CMAKE_BINARY_DIR}/vklayer-mismatch")
  file(MAKE_DIRECTORY "${PMON_VK_MISMATCH_LAYER_DIR}")
  configure_file(
    "${PMON_VK_LAYER_MANIFEST}"
    "${PMON_VK_MISMATCH_LAYER_DIR}/VkLayer_PresentMon.json"
    COPYONLY
  )
  pmon_add_vulkan_layer(pmon_vulkan_layer_mismatch "${PMON_VK_MISMATCH_LAYER_DIR}")
  target_compile_definitions(pmon_vulkan_layer_mismatch PRIVATE PMON_IPC_TEST_BUILD_SALT="mismatch-test")
endif()
