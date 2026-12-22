# Copyright (C) 2026 Intel Corporation
# SPDX-License-Identifier: MIT

# Portable glibc build toolchain (add-portable-glibc-build, design D4).
#
# Pins the glibc baseline to the sysroot named by scripts/portable/sysroot.manifest. Compiles with host clang 21 or newer
# and lld against that sysroot, and links libstdc++ and libgcc statically. Programs (compilers, lld, python3,
# wayland-scanner) come from the host; libraries, headers and pkg-config files come from the sysroot only. Nothing falls
# back to host libraries.
#
# Read only by the portable presets (PMON_PORTABLE=ON). Host presets never include this file.

set(_pmon_portable_linux "${CMAKE_CURRENT_LIST_DIR}/..")
get_filename_component(_pmon_portable_linux "${_pmon_portable_linux}" ABSOLUTE)
set(_pmon_manifest "${_pmon_portable_linux}/scripts/portable/sysroot.manifest")
set(_pmon_sysroot_py "${_pmon_portable_linux}/scripts/portable/sysroot.py")

# 1. Compiler: clang++ of major 21 or newer, C compiler derived from its name (clang++-NN -> clang-NN).
# CMake re-reads this file for its compiler-ABI try_compile scratch projects, where CMAKE_CXX_COMPILER is not set yet and
# the parent cache is not visible. The first pass therefore publishes the resolved compiler in ENV{CXX}, the variable CMake
# itself reads for compiler detection, and later passes take the request from there.
if(CMAKE_CXX_COMPILER)
	set(_pmon_cxx_request "${CMAKE_CXX_COMPILER}")
else()
	set(_pmon_cxx_request "$ENV{CXX}")
endif()
if(NOT _pmon_cxx_request)
	message(FATAL_ERROR "Portable build: no C++ compiler was requested (set CMAKE_CXX_COMPILER, e.g. clang++)")
endif()
unset(_pmon_cxx CACHE)
find_program(_pmon_cxx NAMES "${_pmon_cxx_request}")
if(NOT _pmon_cxx)
	message(FATAL_ERROR "Portable build: C++ compiler '${_pmon_cxx_request}' was not found")
endif()
set(ENV{CXX} "${_pmon_cxx}")
get_filename_component(_pmon_cxx_dir "${_pmon_cxx}" DIRECTORY)
get_filename_component(_pmon_cxx_name "${_pmon_cxx}" NAME)

execute_process(
	COMMAND "${_pmon_cxx}" --version
	OUTPUT_VARIABLE _pmon_version_text
	RESULT_VARIABLE _pmon_version_rc
	ERROR_QUIET
)
string(REGEX MATCH "clang version [0-9]+" _pmon_version_match "${_pmon_version_text}")
if(NOT _pmon_version_rc EQUAL 0 OR NOT _pmon_version_match)
	message(FATAL_ERROR "Portable build requires Clang 21 or newer (could not identify the compiler '${_pmon_cxx}')")
endif()
string(REGEX REPLACE "clang version ([0-9]+)" "\\1" _pmon_clang_major "${_pmon_version_match}")
if(_pmon_clang_major LESS 21)
	message(FATAL_ERROR "Portable build requires Clang 21 or newer (found Clang ${_pmon_clang_major})")
endif()

string(REGEX MATCH "^clang\\+\\+(-[0-9]+)?$" _pmon_cxx_suffix_match "${_pmon_cxx_name}")
if(NOT _pmon_cxx_suffix_match)
	message(FATAL_ERROR "Portable build expects a clang++ compiler (optionally with a -NN suffix), got '${_pmon_cxx_name}'")
endif()
set(_pmon_cc_name "clang${CMAKE_MATCH_1}")
unset(_pmon_cc CACHE)
find_program(_pmon_cc NAMES "${_pmon_cc_name}" HINTS "${_pmon_cxx_dir}")
if(NOT _pmon_cc)
	message(FATAL_ERROR "Portable build: C compiler '${_pmon_cc_name}' was not found next to '${_pmon_cxx}'")
endif()

# 2. Linker: lld of the same toolchain directory first, then PATH.
unset(_pmon_lld CACHE)
find_program(_pmon_lld NAMES "ld.lld-${_pmon_clang_major}" ld.lld HINTS "${_pmon_cxx_dir}")
if(NOT _pmon_lld)
	message(FATAL_ERROR "lld is required for the portable build (install lld or lld-${_pmon_clang_major})")
endif()

# 3. Sysroot: reuse a valid cached entry; acquire only when it is absent (never downloads when valid).
# The cache directory is recorded in the build tree (PMON_SYSROOT_CACHE_DIR, PATH) on first configure and used by every
# later configure, so a reconfigure from a shell with another environment keeps the tree on its own sysroot.
unset(_pmon_python3 CACHE)
find_program(_pmon_python3 NAMES python3)
if(NOT _pmon_python3)
	message(FATAL_ERROR "python3 is required for the portable build (sysroot acquisition)")
endif()
set(_pmon_cache_args "")
if(NOT "$CACHE{PMON_SYSROOT_CACHE_DIR}" STREQUAL "")
	set(_pmon_cache_args --cache-dir "$CACHE{PMON_SYSROOT_CACHE_DIR}")
	if(NOT "$ENV{PMON_SYSROOT_CACHE_DIR}" STREQUAL "")
		file(REAL_PATH "$ENV{PMON_SYSROOT_CACHE_DIR}" _pmon_env_cache)
		file(REAL_PATH "$CACHE{PMON_SYSROOT_CACHE_DIR}" _pmon_recorded_cache)
		if(NOT _pmon_env_cache STREQUAL _pmon_recorded_cache)
			message(WARNING
				"PMON_SYSROOT_CACHE_DIR in the environment ($ENV{PMON_SYSROOT_CACHE_DIR}) differs from this build tree's "
				"recorded sysroot cache ($CACHE{PMON_SYSROOT_CACHE_DIR}); using the recorded one. To use another cache, "
				"delete this build tree and configure again with the new PMON_SYSROOT_CACHE_DIR.")
		endif()
	endif()
endif()
execute_process(
	COMMAND "${_pmon_python3}" "${_pmon_sysroot_py}" path --manifest "${_pmon_manifest}" ${_pmon_cache_args}
	RESULT_VARIABLE _pmon_path_rc
	OUTPUT_VARIABLE _pmon_sysroot
	OUTPUT_STRIP_TRAILING_WHITESPACE
	ERROR_QUIET
)
if(NOT _pmon_path_rc EQUAL 0)
	# Progress and errors of the acquisition stay visible on the console (stderr is not captured here).
	execute_process(
		COMMAND "${_pmon_python3}" "${_pmon_sysroot_py}" ensure --manifest "${_pmon_manifest}" ${_pmon_cache_args}
		RESULT_VARIABLE _pmon_ensure_rc
		OUTPUT_VARIABLE _pmon_sysroot
		OUTPUT_STRIP_TRAILING_WHITESPACE
	)
	if(NOT _pmon_ensure_rc EQUAL 0)
		message(FATAL_ERROR "Portable sysroot acquisition failed (see messages above)")
	endif()
endif()
if(NOT EXISTS "${_pmon_sysroot}/usr/include/features.h")
	message(FATAL_ERROR "Portable sysroot is incomplete: ${_pmon_sysroot}/usr/include/features.h is missing")
endif()

# The compiler and linker flags below are passed to the build unquoted, so a space in any of these paths would split
# one argument into several. Fail with the cause instead.
foreach(_pmon_path_name _pmon_sysroot _pmon_cxx_dir _pmon_lld)
	if("${${_pmon_path_name}}" MATCHES "[ \t]")
		message(FATAL_ERROR "Portable build: ${_pmon_path_name} contains whitespace ('${${_pmon_path_name}}'), which the "
			"portable toolchain does not support. For the sysroot set PMON_SYSROOT_CACHE_DIR to a path without spaces; "
			"for the compiler, use a toolchain installed under such a path.")
	endif()
endforeach()

# Record the cache directory of the sysroot in use (<cache>/<key>/root): on first configure the tree keeps it in the cache,
# and the environment of this configure process carries it to the compiler-probe scratch projects, which cannot see the
# cache.
get_filename_component(_pmon_cache_key_dir "${_pmon_sysroot}" DIRECTORY)
get_filename_component(_pmon_cache_dir "${_pmon_cache_key_dir}" DIRECTORY)
# Always written as a PATH entry: a -DPMON_SYSROOT_CACHE_DIR given without a type is an UNINITIALIZED entry that deploy
# does not accept. The resolved directory equals the recorded or supplied one, so a reconfigure does not change it.
set(PMON_SYSROOT_CACHE_DIR "${_pmon_cache_dir}" CACHE PATH
	"Sysroot cache directory of this portable build tree (recorded on first configure)" FORCE)
set(ENV{PMON_SYSROOT_CACHE_DIR} "${_pmon_cache_dir}")

# 4. Compiler, sysroot and search-path confinement.
set(CMAKE_C_COMPILER "${_pmon_cc}")
set(CMAKE_CXX_COMPILER "${_pmon_cxx}")
set(CMAKE_SYSROOT "${_pmon_sysroot}")
set(CMAKE_FIND_ROOT_PATH "${_pmon_sysroot}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# Debian multiarch directory of the sysroot (usr/lib/x86_64-linux-gnu): the host and the sysroot share the x86-64 GNU
# triplet, and find_library only searches it when the architecture is known.
set(CMAKE_LIBRARY_ARCHITECTURE "x86_64-linux-gnu")

# GCC 15.2 libstdc++ headers and libstdc++.a / libgcc.a come from the sysroot installation, not the host.
set(_pmon_gcc_dir "${_pmon_sysroot}/usr/lib/gcc/x86_64-linux-gnu/15")
set(CMAKE_C_FLAGS_INIT "--gcc-install-dir=${_pmon_gcc_dir}")
set(CMAKE_CXX_FLAGS_INIT "--gcc-install-dir=${_pmon_gcc_dir}")

# Static C++ runtime in every executable and shared object; lld selected explicitly.
set(_pmon_link_flags "--ld-path=${_pmon_lld} -static-libstdc++ -static-libgcc")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_pmon_link_flags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_pmon_link_flags}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_pmon_link_flags}")

# pkg-config resolves only inside the sysroot; relocation comes from the ${pcfiledir} rewrite, not a sysroot prefix.
set(ENV{PKG_CONFIG_LIBDIR}
	"${_pmon_sysroot}/usr/lib/x86_64-linux-gnu/pkgconfig:${_pmon_sysroot}/usr/lib/pkgconfig:${_pmon_sysroot}/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
unset(ENV{PKG_CONFIG_SYSROOT_DIR})

message(STATUS "Portable toolchain: clang ${_pmon_clang_major}, lld ${_pmon_lld}, sysroot ${_pmon_sysroot}")
