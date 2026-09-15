# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_provider_intel_fdinfo STATIC
  src/IntelDrmRenderDiscover.cpp
  src/IntelFdinfoGather.cpp
  src/IntelFdinfoGatherSession.cpp
  src/IntelFdinfoStreamProviderBase.cpp
  src/I915FdinfoStreamProvider.cpp
  src/XeFdinfoStreamProvider.cpp
)
target_link_libraries(pmon_provider_intel_fdinfo PUBLIC pmon_provider_common pmon_common_utilities pmon_msr_core)
target_link_libraries(pmon_provider_intel_fdinfo PRIVATE pmon_msr_internal)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_intel_fdinfo)
