# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_provider_steam_app STATIC
  src/SteamAppResolve.cpp
  src/SteamAppStreamProvider.cpp
)
target_link_libraries(pmon_provider_steam_app PUBLIC pmon_msr_core)
target_link_libraries(pmon_provider_steam_app PRIVATE pmon_msr_internal)
include(${CMAKE_CURRENT_LIST_DIR}/../PmonRegisterProvider.cmake)
pmon_register_measurement_provider(pmon_provider_steam_app)
