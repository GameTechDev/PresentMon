# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_executable(presentmon_linux_integration_tests
  gravitymark_present_capture.cpp
)
target_link_libraries(presentmon_linux_integration_tests PRIVATE Catch2::Catch2WithMain pmon_common_utilities nlohmann_json::nlohmann_json)
target_compile_definitions(presentmon_linux_integration_tests PRIVATE
  PMON_PRESENTMON_EXE="$<TARGET_FILE:presentmon>"
  PMON_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

add_dependencies(presentmon_linux_integration_tests presentmon pmon_vulkan_layer)
if(TARGET pmon_vulkan_layer_mismatch)
  add_dependencies(presentmon_linux_integration_tests pmon_vulkan_layer_mismatch)
  target_compile_definitions(presentmon_linux_integration_tests PRIVATE
    PMON_MISMATCH_LAYER_DIR="$<TARGET_FILE_DIR:pmon_vulkan_layer_mismatch>"
  )
endif()

if(TARGET presentbench2)
  # Every presentbench2_*.cpp here is a live PresentBench2 case; a new case file needs no edit in this list.
  file(GLOB pmon_pb2_integration_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/presentbench2_*.cpp")
  target_sources(presentmon_linux_integration_tests PRIVATE ${pmon_pb2_integration_sources})
  target_link_libraries(presentmon_linux_integration_tests PRIVATE pmon_stb)
  target_compile_definitions(presentmon_linux_integration_tests PRIVATE
    PMON_PRESENTBENCH2_EXE="$<TARGET_FILE:presentbench2>"
  )
  add_dependencies(presentmon_linux_integration_tests presentbench2)
endif()

catch_discover_tests(presentmon_linux_integration_tests
  PROPERTIES LABELS "integration" TIMEOUT 600 RESOURCE_LOCK "gpu"
)
