# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_executable(presentmon src/main.cpp)
target_include_directories(presentmon PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(presentmon PRIVATE
  pmon_common_utilities
  pmon_session
)
add_dependencies(presentmon pmon_vulkan_layer)
