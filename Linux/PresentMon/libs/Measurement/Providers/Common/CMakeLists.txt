# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_provider_common STATIC
  src/Parse.cpp
  src/ReusableTextFile.cpp
  src/PollSourceReadState.cpp
  src/StreamProviderBase.cpp
  src/DerivedStreamProviderBase.cpp
)
target_include_directories(pmon_provider_common PRIVATE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
)
target_link_libraries(pmon_provider_common PUBLIC pmon_common_utilities spdlog::spdlog)
target_link_libraries(pmon_provider_common PRIVATE pmon_msr_internal pmon_msr_core)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_common)
