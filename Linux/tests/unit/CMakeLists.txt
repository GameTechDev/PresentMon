# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

include(${CMAKE_SOURCE_DIR}/cmake/PmonLayoutPaths.cmake)

# Monolith unit binary: every top-level *_test.cpp is compiled in, so adding a test file needs no edit here.
# PresentBench2 tests join below, only when the tool is built.
file(GLOB pmon_unit_test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*_test.cpp")
list(FILTER pmon_unit_test_sources EXCLUDE REGEX "/presentbench2_[^/]*_test\\.cpp$")
add_executable(presentmon_linux_unit_tests ${pmon_unit_test_sources})
target_link_libraries(presentmon_linux_unit_tests PRIVATE
  Catch2::Catch2WithMain
  pmon_common_utilities
  pmon_ipc
  pmon_provider_common
  pmon_session
  pmon_reporting
  pmon_msr_registered
  pmon_msr_internal
  pmon_session_internal
  pmon_vulkan_session
  pmon_vulkan_layer_core
  pmon_vulkan_injected_modules
  pmon_injected_module_present_vulkan
  pmon_injected_framework
  pmon_injected_module_overlay_vulkan
  pmon_overlay_session
  pmon_ui
  pmon_imgui
  pmon_overlay_proto
  pmon_overlay_recorder
  pmon_overlay_recorder_internal
  pmon_inspection_recorder
  pmon_provider_present
  nlohmann_json::nlohmann_json
)
if(TARGET pmon_pb2_core)
  file(GLOB pmon_pb2_unit_test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/presentbench2_*_test.cpp")
  target_sources(presentmon_linux_unit_tests PRIVATE ${pmon_pb2_unit_test_sources})
  target_link_libraries(presentmon_linux_unit_tests PRIVATE pmon_pb2_core)
endif()
target_include_directories(presentmon_linux_unit_tests PRIVATE
  ${PMON_PRODUCT_ROOT}/libs/Measurement/Providers/Common/src
  ${PMON_PRODUCT_ROOT}/libs/Measurement/Providers/IntelHwmonProvider/src
  ${PMON_PRODUCT_ROOT}/libs/Measurement/Providers/PresentProvider/src
)
target_compile_definitions(presentmon_linux_unit_tests PRIVATE
  PMON_PRESENTMON_EXE="$<TARGET_FILE:presentmon>"
  PMON_VERSION_BASE="${PMON_VERSION_BASE}"
  PMON_UNIT_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden"
)
add_dependencies(presentmon_linux_unit_tests presentmon)

catch_discover_tests(presentmon_linux_unit_tests
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  PROPERTIES
    LABELS "unit"
    TIMEOUT ${PMON_UNIT_TEST_TIMEOUT}
    ENVIRONMENT "SteamAppId=730"
)
