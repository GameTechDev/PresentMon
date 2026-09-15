# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Called from each Providers/*/CMakeLists.txt; appends target for WHOLE_ARCHIVE in
# Measurement/CMakeLists.txt (static RegisterPrimaryStreamProvider init).
function(pmon_register_measurement_provider target)
  if(NOT TARGET ${target})
    message(FATAL_ERROR "pmon_register_measurement_provider: no target '${target}'")
  endif()
  target_link_libraries(${target} PRIVATE pmon_warning_flags)
  set_property(GLOBAL APPEND PROPERTY PMON_MSR_WHOLE_ARCHIVE_PROVIDER_TARGETS ${target})
endfunction()
