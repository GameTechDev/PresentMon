# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_provider_proc STATIC src/ProcStreamProvider.cpp)
target_link_libraries(pmon_provider_proc PUBLIC pmon_provider_common pmon_common_utilities pmon_msr_core)
target_link_libraries(pmon_provider_proc PRIVATE pmon_msr_internal)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_proc)
