# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Dependency-sensitive order: each line must run after its link dependencies exist.
add_subdirectory(libs/CommonUtilities)
add_subdirectory(libs/Ipc)
add_subdirectory(libs/InjectedFramework)
add_subdirectory(libs/InjectedFramework/vulkan)
add_subdirectory(libs/Inspection)
add_subdirectory(libs/Measurement)
add_subdirectory(libs/Aggregation)
add_subdirectory(libs/Overlay)
add_subdirectory(libs/Reporting)
add_subdirectory(libs/Session)
add_subdirectory(shared/VulkanLayer)
add_subdirectory(apps/Console)

option(PMON_BUILD_PRESENTBENCH2 "Build PresentBench2 Vulkan validation workload" ON)
if(PMON_BUILD_PRESENTBENCH2)
	add_subdirectory(tools/PresentBench2)
endif()
