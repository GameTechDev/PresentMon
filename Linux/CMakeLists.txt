# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.20)

include(${CMAKE_SOURCE_DIR}/cmake/VersionParse.cmake)

project(presentmon_linux VERSION ${PMON_VERSION_MAJOR}.${PMON_VERSION_MINOR}.${PMON_VERSION_PATCH} LANGUAGES CXX)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	message(FATAL_ERROR
		"PresentMon-Linux requires Clang (clang++). "
		"Use a CMake preset, e.g. cmake --preset clang-debug")
endif()

include(${CMAKE_SOURCE_DIR}/cmake/VersionGenerate.cmake)

# Portable glibc build (portable-release preset): the sysroot pinned by scripts/portable/sysroot.manifest supplies all
# libraries and headers through cmake/PmonPortableToolchain.cmake. Host presets never set this option.
option(PMON_PORTABLE "Portable glibc build: requires the sysroot toolchain (set by the portable presets)" OFF)
if(PMON_PORTABLE)
	if(NOT CMAKE_SYSROOT)
		message(FATAL_ERROR
			"PMON_PORTABLE requires the portable toolchain (cmake/PmonPortableToolchain.cmake), which sets CMAKE_SYSROOT. "
			"Use cmake --preset portable-release")
	endif()
	# Fail closed when C++ implicit include detection came from a stale or failed compiler probe (delete the build tree).
	get_filename_component(_pmon_sysroot_include "${CMAKE_SYSROOT}/usr/include" REALPATH)
	set(_pmon_found_sysroot_include OFF)
	foreach(_pmon_implicit_dir IN LISTS CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
		get_filename_component(_pmon_implicit_real "${_pmon_implicit_dir}" REALPATH)
		if(_pmon_implicit_real STREQUAL _pmon_sysroot_include)
			set(_pmon_found_sysroot_include ON)
		endif()
	endforeach()
	if(NOT _pmon_found_sysroot_include)
		message(FATAL_ERROR
			"C++ implicit include detection does not list ${_pmon_sysroot_include}. "
			"The compiler probe is stale or failed: delete this build tree and reconfigure.")
	endif()
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/scripts/portable/sysroot.manifest")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/scripts/portable/sysroot.py")
endif()

# Presets use build/<preset-name>/ (see CMakePresets.json). A top-level build/ tree is unsupported.
if(CMAKE_BINARY_DIR STREQUAL "${CMAKE_SOURCE_DIR}/build")
	message(FATAL_ERROR
		"Do not configure into '${CMAKE_SOURCE_DIR}/build'. "
		"Use a CMake preset instead, e.g. cmake --preset clang-debug")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

include(${CMAKE_SOURCE_DIR}/cmake/PmonWarningFlags.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/PmonInjectedModule.cmake)

include(FetchContent)
FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.7.1
)
FetchContent_MakeAvailable(Catch2)

FetchContent_Declare(
  spdlog
  GIT_REPOSITORY https://github.com/gabime/spdlog.git
  GIT_TAG v1.15.2
)
set(SPDLOG_USE_STD_FORMAT ON CACHE BOOL "Use std::format instead of bundled fmt" FORCE)
FetchContent_MakeAvailable(spdlog)
if(TARGET spdlog)
  set_target_properties(spdlog PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

FetchContent_Declare(
  CLI11
  GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git
  GIT_TAG v2.6.2
)
FetchContent_MakeAvailable(CLI11)

# Pinned before the 1.92 texture rework, which changes how custom renderers upload the font atlas.
FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.91.9b
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)
include(${CMAKE_SOURCE_DIR}/cmake/PmonImGui.cmake)

# Recorder and tests only: never link into injected framework shared objects (in-layer JSONL is hand-formatted; enforced by
# scripts/check-lib-include-boundaries.sh). The release tarball is a few hundred KB versus ~190 MB for the repo.
FetchContent_Declare(
  nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
)
FetchContent_MakeAvailable(nlohmann_json)

# IPC transport (pmon_ipc): standalone Asio and cereal portable binary, both header-only. SOURCE_SUBDIR names a
# directory without a CMakeLists.txt so only the sources are populated (no install or test targets).
FetchContent_Declare(
  asio
  URL https://github.com/chriskohlhoff/asio/archive/refs/tags/asio-1-30-2.tar.gz
  URL_HASH SHA256=755bd7f85a4b269c67ae0ea254907c078d408cce8e1a352ad2ed664d233780e8
  SOURCE_SUBDIR pmon-headers-only
)
FetchContent_Declare(
  cereal
  URL https://github.com/USCiLab/cereal/archive/refs/tags/v1.3.2.tar.gz
  URL_HASH SHA256=16a7ad9b31ba5880dac55d62b5d6f243c3ebc8d46a3514149e56b5e7ea81f85f
  SOURCE_SUBDIR pmon-headers-only
)
FetchContent_MakeAvailable(asio cereal)
find_package(Threads REQUIRED)
add_library(pmon_asio INTERFACE)
target_include_directories(pmon_asio SYSTEM INTERFACE "${asio_SOURCE_DIR}/asio/include")
target_compile_definitions(pmon_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED)
target_link_libraries(pmon_asio INTERFACE Threads::Threads)
add_library(pmon_cereal INTERFACE)
target_include_directories(pmon_cereal SYSTEM INTERFACE "${cereal_SOURCE_DIR}/include")

# Recorder only: PNG encoding of inspection surface captures (stb_image_write, public domain), pinned by commit.
FetchContent_Declare(
  stb
  URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
  URL_HASH SHA256=87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
  SOURCE_SUBDIR pmon-headers-only
)
FetchContent_MakeAvailable(stb)
add_library(pmon_stb INTERFACE)
target_include_directories(pmon_stb SYSTEM INTERFACE "${stb_SOURCE_DIR}")

# Vulkan headers and Utility Libraries pinned to one SDK release, so the generated layer dispatch table always
# matches the headers it compiles against (distro headers lag: Ubuntu 24.04 ships 1.3.275). Every target that
# finds Vulkan uses these headers; only the loader library still comes from the system.
FetchContent_Declare(
  vulkan_headers
  URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.341.0.tar.gz
  URL_HASH SHA256=d73bc5036b6556b741f6985ff600ca720308c5f2850e4a43ceb498bd3de069e7
  SOURCE_SUBDIR pmon-headers-only
)
FetchContent_Declare(
  vulkan_utility_libraries
  URL https://github.com/KhronosGroup/Vulkan-Utility-Libraries/archive/refs/tags/vulkan-sdk-1.4.341.0.tar.gz
  URL_HASH SHA256=4438cd451b51b5cd13de924bd9d5015c35a06a69e4423452edf79bad646f0469
  SOURCE_SUBDIR pmon-headers-only
)
FetchContent_MakeAvailable(vulkan_headers vulkan_utility_libraries)
set(Vulkan_INCLUDE_DIR "${vulkan_headers_SOURCE_DIR}/include" CACHE PATH "Pinned Vulkan-Headers include dir" FORCE)
# Header-only VUL subset used by the layer core (vk_dispatch_table.h, vk_small_containers.hpp).
add_library(pmon_vulkan_utility INTERFACE)
target_include_directories(pmon_vulkan_utility SYSTEM INTERFACE "${vulkan_utility_libraries_SOURCE_DIR}/include")

include(CTest)
include(Catch)

# Per-test ctest timeout in seconds. Sanitizer builds run several times slower (the present-ingest toggle test
# takes ~320 s under ASan against 13 s in debug), so they get a larger default. Override with -DPMON_UNIT_TEST_TIMEOUT=N.
if(NOT DEFINED PMON_UNIT_TEST_TIMEOUT)
	if(CMAKE_CXX_FLAGS MATCHES "-fsanitize=" OR CMAKE_EXE_LINKER_FLAGS MATCHES "-fsanitize=")
		set(PMON_UNIT_TEST_TIMEOUT 1200)
	else()
		set(PMON_UNIT_TEST_TIMEOUT 60)
	endif()
endif()

add_subdirectory(PresentMon)
include(${CMAKE_SOURCE_DIR}/cmake/PmonAliases.cmake)
pmon_apply_default_warnings()

if(BUILD_TESTING)
	add_subdirectory(tests)
endif()
