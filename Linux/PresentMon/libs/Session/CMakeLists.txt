# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_session_internal INTERFACE)
target_include_directories(pmon_session_internal INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

add_library(pmon_session STATIC
  src/SessionCapture.cpp
  src/SessionCaptureSupport.cpp
  src/SessionCaptureOutputs.cpp
  src/SessionCaptureNaming.cpp
  src/SteamProcess.cpp
  src/SessionHotkeyListener.cpp
  src/WorkloadAutokill.cpp
  src/SessionActivation.cpp
  src/SessionControlWaiter.cpp
  src/CaptureSession.cpp
  src/CaptureSessionConfig.cpp
  src/CaptureSessionErrors.cpp
  src/CaptureSessionSegment.cpp
  src/SegmentIpcEvent.cpp
  src/CaptureSessionSupervisor.cpp
  src/CaptureSessionWorkload.cpp
  src/StaticExportSeeding.cpp
  src/HotkeyCaptureController.cpp
  src/SignalCaptureController.cpp
  src/TimedCaptureController.cpp
  src/MeasurementBootstrap.cpp
  src/Commands.cpp
  src/InjectionEnvironment.cpp
  src/InjectionMethod.cpp
  src/SessionIpcListener.cpp
  src/RemoteControlServer.cpp
  src/RemotePolicy.cpp
  src/RemoteCommands.cpp
)
target_include_directories(pmon_session PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_session PRIVATE pmon_session_internal pmon_framework_environment pmon_vulkan_session nlohmann_json::nlohmann_json)
target_compile_definitions(pmon_session PRIVATE _GNU_SOURCE)
target_link_libraries(pmon_session PUBLIC
  pmon_ipc
  pmon_provider_present
  pmon_overlay_proto
  pmon_overlay_recorder
  pmon_inspection_recorder
  pmon_msr_registered
  pmon_aggregation
  pmon_common_utilities
  pmon_reporting
  spdlog::spdlog
)
set_target_properties(pmon_session PROPERTIES POSITION_INDEPENDENT_CODE ON)
