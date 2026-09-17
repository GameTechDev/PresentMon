# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

include(${CMAKE_SOURCE_DIR}/cmake/PmonIsolatedComponentTest.cmake)

function(pmon_isolated_fixture fixture_dir target_name)
  set(_fixture "${CMAKE_CURRENT_SOURCE_DIR}/${fixture_dir}")
  cmake_parse_arguments(FIX "NO_MEASUREMENT_LINK" "" "UUT_SOURCES;MOCK_IMPL;LINK_LIBRARIES" ${ARGN})
  set(_extra_args)
  if(FIX_NO_MEASUREMENT_LINK)
    list(APPEND _extra_args NO_MEASUREMENT_LINK)
  endif()
  pmon_add_isolated_component_test(${target_name}
    TEST_SOURCE ${_fixture}/test.cpp
    MOCK_INCLUDE_DIR ${_fixture}/mocks
    UUT_SOURCES ${FIX_UUT_SOURCES}
    MOCK_IMPL ${FIX_MOCK_IMPL}
    LINK_LIBRARIES ${FIX_LINK_LIBRARIES}
    ${_extra_args}
  )
  target_include_directories(${target_name} PRIVATE ${_fixture})
endfunction()

pmon_isolated_fixture(session_report_writer presentmon_isolated_session_report_writer_test
  NO_MEASUREMENT_LINK
  UUT_SOURCES ${PMON_REPORTING_SRC_DIR}/SessionReportWriter.cpp
  LINK_LIBRARIES spdlog::spdlog pmon_aggregation pmon_common_utilities
)

pmon_isolated_fixture(frame_csv_writer presentmon_isolated_frame_csv_writer_test
  NO_MEASUREMENT_LINK
  UUT_SOURCES
    ${PMON_REPORTING_SRC_DIR}/FrameCsvWriter.cpp
    ${PMON_REPORTING_SRC_DIR}/CsvFormatting.cpp
  LINK_LIBRARIES spdlog::spdlog pmon_aggregation pmon_common_utilities
)

pmon_isolated_fixture(telemetry_summary_csv_writer presentmon_isolated_telemetry_summary_csv_writer_test
  NO_MEASUREMENT_LINK
  UUT_SOURCES
    ${PMON_REPORTING_SRC_DIR}/TelemetrySummaryCsvWriter.cpp
    ${PMON_REPORTING_SRC_DIR}/CsvFormatting.cpp
  LINK_LIBRARIES spdlog::spdlog pmon_aggregation pmon_common_utilities
)

pmon_isolated_fixture(stream_provider_bootstrap presentmon_isolated_stream_provider_bootstrap_test
  NO_MEASUREMENT_LINK
  UUT_SOURCES
    ${PMON_PRODUCT_ROOT}/libs/Measurement/Providers/Common/src/StreamProviderBase.cpp
    ${PMON_PRODUCT_ROOT}/libs/Measurement/src/PollScheduler.cpp
    ${PMON_PRODUCT_ROOT}/libs/Measurement/src/StreamEventIds.cpp
  LINK_LIBRARIES spdlog::spdlog pmon_common_utilities
)

pmon_isolated_fixture(workload_autokill presentmon_isolated_workload_autokill_test
  NO_MEASUREMENT_LINK
  UUT_SOURCES ${PMON_SESSION_SRC_DIR}/WorkloadAutokill.cpp
  LINK_LIBRARIES spdlog::spdlog
)
target_include_directories(presentmon_isolated_workload_autokill_test PRIVATE ${PMON_SESSION_SRC_DIR})
