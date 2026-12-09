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

if(TARGET presentbench2)
  target_sources(presentmon_linux_integration_tests PRIVATE presentbench2_present_capture.cpp)
  target_compile_definitions(presentmon_linux_integration_tests PRIVATE
    PMON_PRESENTBENCH2_EXE="$<TARGET_FILE:presentbench2>"
  )
  add_dependencies(presentmon_linux_integration_tests presentbench2)
endif()

catch_discover_tests(presentmon_linux_integration_tests
  PROPERTIES LABELS "integration" TIMEOUT 600 RESOURCE_LOCK "gpu"
)
