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

include(CTest)
include(Catch)

add_subdirectory(PresentMon)
include(${CMAKE_SOURCE_DIR}/cmake/PmonAliases.cmake)
pmon_apply_default_warnings()

if(BUILD_TESTING)
	add_subdirectory(tests)
endif()
