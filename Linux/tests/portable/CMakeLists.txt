# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Portable glibc release checks (openspec change add-portable-glibc-build). Included only by the portable preset
# (tests/CMakeLists.txt), so the host presets never register these tests.

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Layer probe: dlopen the layer and resolve its loader entry point under the sysroot loader (run by the runtime test).
add_executable(pmon_layer_probe layer_probe.cpp)
target_compile_definitions(pmon_layer_probe PRIVATE _GNU_SOURCE)

# Gate: every ELF output of the portable build against the pinned glibc baseline and the layer export list.
set(_pmon_gate_dirs "${CMAKE_BINARY_DIR}" "${CMAKE_BINARY_DIR}/vklayer")
if(PMON_IPC_TEST_IDENTITY_LAYER)
	list(APPEND _pmon_gate_dirs "${CMAKE_BINARY_DIR}/vklayer-mismatch")
endif()
# Host-leakage check: compile, link and search-path confinement of the portable build (same label as the other checks).
add_test(NAME PortableHostLeakage
	COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/scripts/portable/check-host-leakage.py"
		--build-dir "${CMAKE_BINARY_DIR}"
		--sysroot "${CMAKE_SYSROOT}"
		--cxx "${CMAKE_CXX_COMPILER}")

add_test(NAME PortableGlibcCompatGate
	COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/scripts/portable/check-glibc-compat.py" ${_pmon_gate_dirs})

# Old-glibc runtime test: the outputs run under the sysroot's glibc 2.35 loader, with loaded-object confinement.
if(NOT TARGET presentbench2)
	message(FATAL_ERROR "The portable test suite requires the presentbench2 target (PMON_BUILD_PRESENTBENCH2 must be ON)")
endif()
add_test(NAME PortableOldGlibcRuntime
	COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/scripts/portable/run-old-glibc-runtime-test.py"
		--sysroot "${CMAKE_SYSROOT}"
		--presentmon "$<TARGET_FILE:presentmon>"
		--presentbench2 "$<TARGET_FILE:presentbench2>"
		--layer "$<TARGET_FILE:pmon_vulkan_layer>"
		--probe "$<TARGET_FILE:pmon_layer_probe>"
		--tests-dir "${CMAKE_BINARY_DIR}")

set_tests_properties(PortableHostLeakage PortableGlibcCompatGate PortableOldGlibcRuntime PROPERTIES
	LABELS portable
	TIMEOUT 900
	WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
)
