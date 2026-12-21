# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# API-neutral graphics interception runtime (injected framework): config, isolated logging, identities, module services over the
# shared IPC client. Statically linked into every injected framework shared object (PIC, hidden visibility); never into presentmon
# (which only reads FrameworkEnvironment.h).
add_library(pmon_injected_framework STATIC
  src/FrameworkConfig.cpp
  src/Inspection.cpp
  src/Log.cpp
  src/ModuleServices.cpp
  src/Framework.cpp
)
target_include_directories(pmon_injected_framework PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(pmon_injected_framework PUBLIC
  pmon_ipc
  pmon_common_utilities
  spdlog::spdlog
)
target_compile_definitions(pmon_injected_framework PRIVATE _GNU_SOURCE)
target_compile_options(pmon_injected_framework PRIVATE -fvisibility=hidden)
set_target_properties(pmon_injected_framework PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Header-only view for the recorder: the environment contract presentmon writes (FrameworkEnvironment.h).
add_library(pmon_framework_environment INTERFACE)
target_include_directories(pmon_framework_environment INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
