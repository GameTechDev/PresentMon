# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Shared IPC: wire records, cereal codec, injected framework client runtime, raw-event publisher, recorder reactor.
# Linked into the injected framework shared object and the recorder, so it is PIC with hidden visibility; Asio stays private.
add_library(pmon_ipc STATIC
  src/RemoteControl.cpp
  src/AsioSupport.cpp
  src/ClientRuntime.cpp
  src/RecorderReactor.cpp
  src/PacketCodec.cpp
  src/RawEventPublisher.cpp
  src/RecordDeclaration.cpp
  src/Wire.cpp
)
set_target_properties(pmon_ipc PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)
target_include_directories(pmon_ipc PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_ipc
  PUBLIC pmon_cereal pmon_common_utilities
  PRIVATE pmon_asio
)
target_compile_definitions(pmon_ipc PRIVATE _GNU_SOURCE)
