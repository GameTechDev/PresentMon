# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

add_subdirectory(unit)
add_subdirectory(integration)
add_subdirectory(unit/isolated)

# Portable glibc release checks: registered only by the portable preset (PMON_PORTABLE).
if(PMON_PORTABLE)
	add_subdirectory(portable)
endif()
