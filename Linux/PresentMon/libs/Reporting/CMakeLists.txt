# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_reporting STATIC
  src/SessionReportWriter.cpp
  src/CsvFormatting.cpp
  src/FrameCsvWriter.cpp
  src/TelemetrySummaryCsvWriter.cpp
  src/CaptureSegmentFrameOutput.cpp
  src/CaptureSegmentSummaryOutput.cpp
)
target_include_directories(pmon_reporting PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_reporting PUBLIC pmon_aggregation PRIVATE pmon_common_utilities nlohmann_json::nlohmann_json)
set(PMON_REPORTING_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src" CACHE INTERNAL "Reporting production sources directory")
