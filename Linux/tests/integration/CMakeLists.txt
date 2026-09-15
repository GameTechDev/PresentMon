# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_executable(presentmon_linux_integration_tests
  gravitymark_present_capture.cpp
)
target_link_libraries(presentmon_linux_integration_tests PRIVATE Catch2::Catch2WithMain pmon_common_utilities)
target_compile_definitions(presentmon_linux_integration_tests PRIVATE
  PMON_PRESENTMON_EXE="$<TARGET_FILE:presentmon>"
  PMON_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

add_dependencies(presentmon_linux_integration_tests presentmon pmon_vulkan_layer)

catch_discover_tests(presentmon_linux_integration_tests
  PROPERTIES LABELS "integration" TIMEOUT 600
)
