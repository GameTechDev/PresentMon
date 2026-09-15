# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_provider_intel_xe_gt STATIC
  src/IntelXeGtClockDiscover.cpp
  src/XeGtClockStreamProvider.cpp
)
target_link_libraries(pmon_provider_intel_xe_gt PUBLIC pmon_provider_common pmon_common_utilities pmon_msr_core)
target_link_libraries(pmon_provider_intel_xe_gt PRIVATE pmon_provider_intel_fdinfo pmon_msr_internal)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_intel_xe_gt)
