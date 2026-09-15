# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_executable(PresentMon::presentmon ALIAS presentmon)
add_library(PresentMon::common_utilities ALIAS pmon_common_utilities)
add_library(PresentMon::session ALIAS pmon_session)
add_library(PresentMon::session_internal ALIAS pmon_session_internal)
add_library(PresentMon::aggregation ALIAS pmon_aggregation)
add_library(PresentMon::msr ALIAS pmon_msr_core)
add_library(PresentMon::msr_core ALIAS pmon_msr_core)
add_library(PresentMon::reporting ALIAS pmon_reporting)
add_library(PresentMon::vulkan_layer ALIAS pmon_vulkan_layer)
add_library(PresentMon::provider_common ALIAS pmon_provider_common)
add_library(PresentMon::provider_proc ALIAS pmon_provider_proc)
add_library(PresentMon::provider_intel_rapl ALIAS pmon_provider_intel_rapl)
add_library(PresentMon::provider_intel_fdinfo ALIAS pmon_provider_intel_fdinfo)
add_library(PresentMon::provider_intel_hwmon ALIAS pmon_provider_intel_hwmon)
add_library(PresentMon::provider_vulkan_present ALIAS pmon_provider_vulkan_present)
add_library(PresentMon::vulkan_layer_host ALIAS pmon_vulkan_layer_host)
