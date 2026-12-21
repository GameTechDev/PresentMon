# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Dear ImGui core (no platform/renderer backend): the overlay ships its own Vulkan ImDrawData renderer.
# Expects FetchContent_MakeAvailable(imgui) to have populated imgui_SOURCE_DIR (imgui has no CMakeLists).
if(NOT DEFINED imgui_SOURCE_DIR)
  message(FATAL_ERROR "PmonImGui.cmake: imgui_SOURCE_DIR is not set; declare and fetch imgui first")
endif()

add_library(pmon_imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
)
target_include_directories(pmon_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR})
# The overlay never reads or writes imgui.ini / log files and never needs the deprecated API surface.
target_compile_definitions(pmon_imgui PUBLIC
  IMGUI_DISABLE_OBSOLETE_FUNCTIONS
  IMGUI_DISABLE_FILE_FUNCTIONS
)
target_compile_options(pmon_imgui PRIVATE -fvisibility=hidden -w)
set_target_properties(pmon_imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)
