# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Host-linked Vulkan runtime knowledge for Session: layer identity, runtime directory validation and loader environment
# edits. Std-only and never linked into the injected layer; see the per-API split convention in
# docs/INJECTED_FRAMEWORK_ARCHITECTURE.md.
add_library(pmon_vulkan_session STATIC
  src/LoaderEnvironment.cpp
)
target_include_directories(pmon_vulkan_session PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_vulkan_session PUBLIC pmon_framework_environment)
