# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_library(pmon_warning_flags INTERFACE)
target_compile_options(pmon_warning_flags INTERFACE
  -Wall -Wextra -Wpedantic -Werror -Wmissing-designated-field-initializers
)

set(PMON_WARNING_TARGETS
  presentmon
  presentmon_linux_unit_tests
  presentmon_linux_integration_tests
  pmon_common_utilities
  pmon_ipc
  pmon_session
  pmon_aggregation
  pmon_msr_core
  pmon_reporting
  pmon_vulkan_layer
  pmon_vulkan_layer_mismatch
  pmon_vulkan_layer_core
  pmon_vulkan_session
  pmon_injected_framework
  pmon_vulkan_injected_modules
  pmon_ui
  pmon_overlay_session
  pmon_provider_present
  pmon_inspection_recorder
  CACHE INTERNAL "Targets that receive pmon_warning_flags"
)

function(pmon_apply_default_warnings)
  foreach(target ${PMON_WARNING_TARGETS})
    if(TARGET ${target})
      target_link_libraries(${target} PRIVATE pmon_warning_flags)
    endif()
  endforeach()
endfunction()
