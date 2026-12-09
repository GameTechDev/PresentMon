# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

include(${CMAKE_SOURCE_DIR}/cmake/PmonLayoutPaths.cmake)

add_executable(presentmon_linux_unit_tests
  monotonic_clock_test.cpp
  strong_scalar_test.cpp
  present_event_transport_test.cpp
  session_report_test.cpp
  frame_csv_test.cpp
  absolute_directory_test.cpp
  run_child_argv_test.cpp
  version_cli_test.cpp
  steam_process_test.cpp
  steam_app_resolve_test.cpp
  session_capture_naming_test.cpp
  vulkan_capture_host_test.cpp
  capture_hotkey_binding_test.cpp
  capture_signal_toggle_test.cpp
  capture_sighup_test.cpp
  capture_startup_test.cpp
  layer_log_test.cpp
  vklayer_manifest_test.cpp
  telemetry_parse_test.cpp
  telemetry_frame_csv_test.cpp
  telemetry_fdinfo_gather_test.cpp
  intel_gpu_hwmon_common_test.cpp
  intel_drm_memory_query_test.cpp
  intel_xe_gt_clock_discover_test.cpp
  telemetry_rapl_gather_test.cpp
  intel_rapl_permission_test.cpp
  string_util_test.cpp
  read_file_to_string_test.cpp
  csv_formatting_test.cpp
  stream_export_formatting_test.cpp
  stream_poll_schedule_test.cpp
  stream_catalog_describe_test.cpp
  telemetry_capture_test.cpp
  export_measurement_requirements_test.cpp
  session_default_loadout_test.cpp
  session_gpu_loadout_test.cpp
  measurement_coordinator_activation_test.cpp
  logical_device_test.cpp
  measurement_coordinator_scope_test.cpp
  measurement_coordinator_poll_dispatch_test.cpp
  measurement_coordinator_poll_ci_test.cpp
  measurement_coordinator_derived_test.cpp
  measurement_coordinator_discovery_context_test.cpp
  catalog_availability_resolver_test.cpp
  measurement_coordinator_static_test.cpp
  measurement_registry_upstream_test.cpp
  measurement_event_test.cpp
  frame_record_collector_test.cpp
  frame_export_catalog_test.cpp
  poll_scheduler_fingerprint_test.cpp
  telemetry_summary_csv_test.cpp
  log_format_extended_test.cpp
  session_control_waiter_test.cpp
  poll_scheduler_test.cpp
  coordinator_router_sink_test.cpp
  capture_segment_fanout_test.cpp
  stream_coordinator_test.cpp
  derived_stream_provider_test.cpp
  capture_session_segment_test.cpp
  session_capture_workload_policy_test.cpp
  capture_session_workload_steam_lock_test.cpp
  poll_source_read_state_test.cpp
)
target_link_libraries(presentmon_linux_unit_tests PRIVATE
  Catch2::Catch2WithMain
  pmon_common_utilities
  pmon_provider_common
  pmon_session
  pmon_reporting
  pmon_msr_registered
  pmon_msr_internal
  pmon_session_internal
)
if(TARGET pmon_pb2_core)
  target_sources(presentmon_linux_unit_tests PRIVATE
    presentbench2_json_test.cpp
    presentbench2_cube_scene_test.cpp
    presentbench2_control_test.cpp
    presentbench2_frame_loop_test.cpp
    presentbench2_cli_test.cpp
    presentbench2_interval_waiter_test.cpp
    presentbench2_platform_selection_test.cpp
    presentbench2_run_status_test.cpp
  )
  target_link_libraries(presentmon_linux_unit_tests PRIVATE pmon_pb2_core)
endif()
target_include_directories(presentmon_linux_unit_tests PRIVATE
  ${PMON_PRODUCT_ROOT}/libs/Measurement/Providers/Common/src
  ${PMON_PRODUCT_ROOT}/libs/Measurement/Providers/IntelHwmonProvider/src
)
target_compile_definitions(presentmon_linux_unit_tests PRIVATE
  PMON_PRESENTMON_EXE="$<TARGET_FILE:presentmon>"
  PMON_VERSION_BASE="${PMON_VERSION_BASE}"
)
add_dependencies(presentmon_linux_unit_tests presentmon)

catch_discover_tests(presentmon_linux_unit_tests
  PROPERTIES
    LABELS "unit"
    TIMEOUT 60
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
)
