# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

find_program(PMON_GIT_EXECUTABLE git)
set(PMON_GIT_SHA "unknown")
set(PMON_GIT_DIRTY "no")
if(PMON_GIT_EXECUTABLE)
  execute_process(
    COMMAND "${PMON_GIT_EXECUTABLE}" -C "${CMAKE_SOURCE_DIR}" rev-parse --short HEAD
    OUTPUT_VARIABLE PMON_GIT_SHA_OUT
    ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )
  if(PMON_GIT_SHA_OUT)
    set(PMON_GIT_SHA "${PMON_GIT_SHA_OUT}")
  endif()
  execute_process(
    COMMAND "${PMON_GIT_EXECUTABLE}" -C "${CMAKE_SOURCE_DIR}" diff --quiet HEAD --
    RESULT_VARIABLE PMON_GIT_DIFF_RESULT
    ERROR_QUIET
  )
  if(NOT PMON_GIT_DIFF_RESULT EQUAL 0)
    set(PMON_GIT_DIRTY "yes")
  endif()
endif()

string(TIMESTAMP PMON_BUILD_TIMESTAMP_UTC UTC)

set(PMON_COMPILER_ID "Clang ${CMAKE_CXX_COMPILER_VERSION}")

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "")
  set(PMON_TARGET_TRIPLET "unknown-linux-gnu")
else()
  set(PMON_TARGET_TRIPLET "${CMAKE_SYSTEM_PROCESSOR}-linux-gnu")
endif()

set(PMON_GENERATED_INCLUDE_DIR "${CMAKE_BINARY_DIR}/generated/include")
set(PMON_VERSION_HEADER "${PMON_GENERATED_INCLUDE_DIR}/CommonUtilities/Version.h")
configure_file(
  "${CMAKE_SOURCE_DIR}/PresentMon/libs/CommonUtilities/include/CommonUtilities/Version.h.in"
  "${PMON_VERSION_HEADER}"
  @ONLY
)
