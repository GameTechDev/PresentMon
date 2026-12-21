# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

include(${CMAKE_SOURCE_DIR}/cmake/PmonLayoutPaths.cmake)

function(pmon_add_isolated_component_test name)
  set(options NO_MEASUREMENT_LINK)
  set(oneValueArgs TEST_SOURCE MOCK_INCLUDE_DIR)
  set(multiValueArgs UUT_SOURCES MOCK_IMPL EXTRA_SOURCES LINK_LIBRARIES)
  cmake_parse_arguments(PIC "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

  if(NOT PIC_TEST_SOURCE)
    message(FATAL_ERROR "pmon_add_isolated_component_test(${name}): TEST_SOURCE is required")
  endif()
  if(NOT PIC_UUT_SOURCES)
    message(FATAL_ERROR "pmon_add_isolated_component_test(${name}): UUT_SOURCES is required")
  endif()
  if(NOT PIC_MOCK_INCLUDE_DIR)
    message(FATAL_ERROR "pmon_add_isolated_component_test(${name}): MOCK_INCLUDE_DIR is required")
  endif()

  set(_sources ${PIC_TEST_SOURCE} ${PIC_UUT_SOURCES} ${PIC_EXTRA_SOURCES} ${PIC_MOCK_IMPL})
  add_executable(${name} ${_sources})

  target_include_directories(${name} BEFORE PRIVATE
    ${PIC_MOCK_INCLUDE_DIR}
    ${PMON_PRODUCT_ROOT}/libs/Measurement/src
    ${PMON_PRODUCT_ROOT}/libs/Measurement/Providers/Common/src
    ${PMON_REPORTING_INCLUDE_DIR}
    ${PMON_MEASUREMENT_INCLUDE_DIR}
    ${PMON_SESSION_INCLUDE_DIR}
    ${PMON_AGGREGATION_INCLUDE_DIR}
    ${PMON_COMMON_UTILITIES_INCLUDE_DIR}
  )

  set(_link_libs Catch2::Catch2WithMain ${PIC_LINK_LIBRARIES})
  if(NOT PIC_NO_MEASUREMENT_LINK)
    list(APPEND _link_libs pmon_session pmon_aggregation pmon_msr_registered pmon_msr_internal)
  endif()
  target_link_libraries(${name} PRIVATE ${_link_libs} pmon_session_internal)
  pmon_apply_default_warnings_to_target(${name})

  catch_discover_tests(${name}
    PROPERTIES
      LABELS "unit"
      TIMEOUT ${PMON_UNIT_TEST_TIMEOUT}
      WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  )
endfunction()

function(pmon_apply_default_warnings_to_target target)
  if(TARGET pmon_warning_flags)
    target_link_libraries(${target} PRIVATE pmon_warning_flags)
  endif()
endfunction()
