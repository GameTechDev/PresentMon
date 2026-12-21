# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_common_utilities STATIC
  src/StringUtil.cpp
  src/ReadFileToString.cpp
  src/Version.cpp
  src/cli/CliFramework.cpp
  src/log/LogLevel.cpp
  src/log/LogFormat.cpp
  src/log/LogDestination.cpp
  src/log/LogSpdlog.cpp
  src/log/IsolatedEnvLogger.cpp
  src/log/SpdlogInit.cpp
  src/diag/JsonlLogLine.cpp
  src/diag/LogFields.cpp
  src/diag/LogFormatMode.cpp
  src/MonotonicClock.cpp
  src/sys/ForkGeneration.cpp
  src/sys/ProcessGroups.cpp
)
set_target_properties(pmon_common_utilities PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(pmon_common_utilities PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<BUILD_INTERFACE:${PMON_GENERATED_INCLUDE_DIR}>
)
target_link_libraries(pmon_common_utilities PUBLIC CLI11::CLI11 spdlog::spdlog)
target_compile_definitions(pmon_common_utilities PRIVATE _GNU_SOURCE)
