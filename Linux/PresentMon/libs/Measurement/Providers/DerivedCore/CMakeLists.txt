# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_provider_derived_core STATIC
  src/DerivedCoreStreamProvider.cpp
)
target_link_libraries(pmon_provider_derived_core PUBLIC pmon_msr_core)
target_link_libraries(pmon_provider_derived_core PRIVATE pmon_msr_internal)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_derived_core)
