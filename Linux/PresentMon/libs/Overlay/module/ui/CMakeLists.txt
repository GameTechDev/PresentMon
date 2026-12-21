# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Retained UI framework (pmon::lin::ui): transactional store, style tokens, components, semantic tree, graph
# buffers, and the ImGui backend adapter. Only src/backend/ includes imgui.h; public headers forward-declare it.
add_library(pmon_ui STATIC
  src/Components.cpp
  src/SeriesBuffer.cpp
  src/Metrics.cpp
  src/Semantic.cpp
  src/StyleTokens.cpp
  src/UiStore.cpp
  src/backend/ImGuiBackend.cpp
)
target_include_directories(pmon_ui PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_ui PRIVATE pmon_imgui pmon_common_utilities)
target_compile_options(pmon_ui PRIVATE -fvisibility=hidden)
set_target_properties(pmon_ui PROPERTIES POSITION_INDEPENDENT_CODE ON)
