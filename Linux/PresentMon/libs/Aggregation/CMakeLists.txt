# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_aggregation STATIC
  src/FrameRecord.cpp
  src/FrameRecordCollector.cpp
  src/SegmentSummary.cpp
  src/SegmentSummaryAccumulator.cpp
)
target_include_directories(pmon_aggregation PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_aggregation PUBLIC pmon_msr_core)
set(PMON_AGGREGATION_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src" PARENT_SCOPE)
