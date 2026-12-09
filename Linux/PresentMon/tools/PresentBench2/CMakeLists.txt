# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

enable_language(C)
find_package(Vulkan REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)
find_package(Python3 COMPONENTS Interpreter)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
set(XDG_SHELL_XML "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")
if(NOT EXISTS "${XDG_SHELL_XML}")
	message(FATAL_ERROR "xdg-shell.xml not found at ${XDG_SHELL_XML}")
endif()

set(PB2_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${PB2_GEN_DIR}")
set(XDG_SHELL_CLIENT_HEADER "${PB2_GEN_DIR}/xdg-shell-client-protocol.h")
set(XDG_SHELL_CLIENT_CODE "${PB2_GEN_DIR}/xdg-shell-protocol.c")

add_custom_command(
	OUTPUT "${XDG_SHELL_CLIENT_HEADER}"
	COMMAND "${WAYLAND_SCANNER}" client-header "${XDG_SHELL_XML}" "${XDG_SHELL_CLIENT_HEADER}"
	DEPENDS "${XDG_SHELL_XML}"
	VERBATIM
)
add_custom_command(
	OUTPUT "${XDG_SHELL_CLIENT_CODE}"
	COMMAND "${WAYLAND_SCANNER}" private-code "${XDG_SHELL_XML}" "${XDG_SHELL_CLIENT_CODE}"
	DEPENDS "${XDG_SHELL_XML}"
	VERBATIM
)

add_library(pmon_pb2_xdg_shell STATIC "${XDG_SHELL_CLIENT_CODE}" "${XDG_SHELL_CLIENT_HEADER}")
target_include_directories(pmon_pb2_xdg_shell PUBLIC "${PB2_GEN_DIR}")
target_link_libraries(pmon_pb2_xdg_shell PUBLIC PkgConfig::WAYLAND_CLIENT)
set_target_properties(pmon_pb2_xdg_shell PROPERTIES LINKER_LANGUAGE C)

add_library(pmon_pb2_core STATIC
	src/CliOptions.cpp
	src/App.cpp
	src/FrameLoop.cpp
	src/ControlServer.cpp
	src/IntervalWaiter.cpp
	src/RunStatus.cpp
	src/Capabilities.cpp
	src/JsonWriter.cpp
	src/scene/CubeScene.cpp
	src/wsi/CreateWindow.cpp
	src/wsi/WaylandWindow.cpp
	src/wsi/XcbWindow.cpp
	src/render/VulkanRenderer.cpp
)
target_include_directories(pmon_pb2_core
	PUBLIC
		"${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(pmon_pb2_core
	PUBLIC
		pmon_common_utilities
		Vulkan::Vulkan
	PRIVATE
		pmon_pb2_xdg_shell
		PkgConfig::WAYLAND_CLIENT
		PkgConfig::XCB
)

add_executable(presentbench2 src/main.cpp)
target_link_libraries(presentbench2 PRIVATE pmon_pb2_core)
set_target_properties(presentbench2 PROPERTIES OUTPUT_NAME "presentbench2")

list(APPEND PMON_WARNING_TARGETS presentbench2 pmon_pb2_core)
set(PMON_WARNING_TARGETS "${PMON_WARNING_TARGETS}" CACHE INTERNAL "Targets that receive pmon_warning_flags" FORCE)

if(Python3_EXECUTABLE)
	add_test(
		NAME PresentBench2.SpirvUpToDate
		COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/generate-presentbench2-spirv.py" --check
	)
	set_tests_properties(PresentBench2.SpirvUpToDate PROPERTIES LABELS "unit")
endif()
