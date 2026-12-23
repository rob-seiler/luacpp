# Specify the minimum version for CMake
cmake_minimum_required(VERSION 3.10...3.31) # same policy range as the root

# Not plain "lua": the name would clash with a consumer's own `lua` target
# when luaembed is used via add_subdirectory / FetchContent.
project(luaembed_lua)
set(CMAKE_CXX_STANDARD 17)

# When the embedder enables C-module loading on Windows we need lua as a
# DLL so that the host EXE and any LoadLibrary'd module share the same
# Lua image. On POSIX a single static lua is enough; dlopen'd modules
# resolve lua_* against the host executable's exported symbols.
if(LUAEMBED_ENABLE_CMODULE_LOADING AND WIN32)
	add_library(${PROJECT_NAME} SHARED)
	set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME lua) # lua.dll
	target_compile_definitions(${PROJECT_NAME}
		PRIVATE   LUA_BUILD_AS_DLL  # inside lua.dll: LUA_API -> dllexport
		INTERFACE LUA_BUILD_AS_DLL  # consumers:     LUA_API -> dllimport
	)
else()
	add_library(${PROJECT_NAME} STATIC)
	# Debug and Release archives side by side in one install prefix. Not on
	# lua.dll above: C modules bind to that file name.
	set_target_properties(${PROJECT_NAME} PROPERTIES DEBUG_POSTFIX d)
endif()
add_library(luaembed::lua ALIAS ${PROJECT_NAME})
# Installed as luaembed::lua too (export namespace luaembed:: + this name).
set_target_properties(${PROJECT_NAME} PROPERTIES EXPORT_NAME lua)

# The Lua sources are unpacked into the build tree, never into the source
# tree: a read-only checkout and several build directories side by side keep
# working. A stamp records which tarball was unpacked; a different tarball
# (an update in extern/lua) replaces the sources on the next configure.
# One tarball per supported minor version; LUAEMBED_LUA_VERSION picks it.
if(NOT DEFINED LUAEMBED_LUA_VERSION)
	set(LUAEMBED_LUA_VERSION "5.5")
endif()
file(GLOB LUA_TARBALLS "${PROJECT_SOURCE_DIR}/lua-${LUAEMBED_LUA_VERSION}.*.tar.gz")
list(LENGTH LUA_TARBALLS LUA_TARBALL_COUNT)
if(NOT LUA_TARBALL_COUNT EQUAL 1)
	message(FATAL_ERROR "Expected exactly one lua-${LUAEMBED_LUA_VERSION}.*.tar.gz in ${PROJECT_SOURCE_DIR}, found ${LUA_TARBALL_COUNT}")
endif()
list(GET LUA_TARBALLS 0 LUA_TARBALL)
get_filename_component(LUA_TARBALL_NAME "${LUA_TARBALL}" NAME)
string(REGEX REPLACE "\\.tar\\.gz$" "" LUA_DIST_NAME "${LUA_TARBALL_NAME}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LUA_TARBALL}")

set(LUA_EXTRACT_DIR "${CMAKE_CURRENT_BINARY_DIR}/lua-dist")
set(LUA_STAMP "${LUA_EXTRACT_DIR}/.unpacked")
set(LUA_UNPACKED "")
if(EXISTS "${LUA_STAMP}")
	file(READ "${LUA_STAMP}" LUA_UNPACKED)
endif()
if(NOT LUA_UNPACKED STREQUAL LUA_TARBALL_NAME)
	message(STATUS "Unpacking ${LUA_TARBALL_NAME}")
	file(REMOVE_RECURSE "${LUA_EXTRACT_DIR}")
	file(MAKE_DIRECTORY "${LUA_EXTRACT_DIR}")
	execute_process(
		COMMAND ${CMAKE_COMMAND} -E tar xzf "${LUA_TARBALL}"
		WORKING_DIRECTORY "${LUA_EXTRACT_DIR}"
		RESULT_VARIABLE LUA_UNPACK_RESULT
	)
	if(NOT LUA_UNPACK_RESULT EQUAL 0 OR NOT EXISTS "${LUA_EXTRACT_DIR}/${LUA_DIST_NAME}/src/lua.h")
		message(FATAL_ERROR "Unpacking ${LUA_TARBALL} failed")
	endif()
	file(WRITE "${LUA_STAMP}" "${LUA_TARBALL_NAME}")
endif()
set(LUA_SRC_DIR "${LUA_EXTRACT_DIR}/${LUA_DIST_NAME}/src")

file(GLOB SRC_FILES "${LUA_SRC_DIR}/*.c")
# lua.c (the interpreter, with main) and luac.c (the compiler) are programs,
# not part of the library.
list(FILTER SRC_FILES EXCLUDE REGEX "/luac?\\.c$")
target_sources(${PROJECT_NAME} PRIVATE ${SRC_FILES})
# luaembed's read-only fast paths through Lua internals (#90): built with the
# internal headers of this Lua, which stay unchanged.
target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fastpath/luaembed_fastpath.cpp")

# Force C++ compilation of Lua sources. This makes Lua errors propagate as
# C++ exceptions (luaconf.h: LUAI_THROW = throw when __cplusplus is defined),
# which is required for C++ destructors in binding code (notably the Guard
# in State::anchorOwned) to run reliably across platforms. Under C compilation
# Lua uses setjmp/longjmp; on Linux+g++/clang that bypasses destructors and
# turns an OOM in the middle of anchorOwned into use-after-free.
set_source_files_properties(${SRC_FILES} PROPERTIES LANGUAGE CXX)

if(LUAEMBED_ENABLE_LTO)
	luaembed_require_lto()
	set_property(TARGET ${PROJECT_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
	# The interpreter loop (luaV_execute) stays out: LTO's extra inlining
	# slowed an arithmetic loop by ~20 % (MSVC); the gain is in the API
	# functions the bindings call (#87).
	if(MSVC)
		set_source_files_properties("${LUA_SRC_DIR}/lvm.c" PROPERTIES COMPILE_OPTIONS "/GL-")
	else()
		set_source_files_properties("${LUA_SRC_DIR}/lvm.c" PROPERTIES COMPILE_OPTIONS "-fno-lto")
	endif()
endif()

# Profile-guided optimization (LUAEMBED_LUA_PGO, docs/lua-pgo.md). Lua only:
# the interpreter, tables, strings and the collector are where it pays.
if(LUAEMBED_LUA_PGO)
	string(TOUPPER "${LUAEMBED_LUA_PGO}" LUA_PGO_MODE)
	if(NOT LUA_PGO_MODE MATCHES "^(GENERATE|USE)$")
		message(FATAL_ERROR "LUAEMBED_LUA_PGO: expected GENERATE or USE, got '${LUAEMBED_LUA_PGO}'")
	endif()
	if(MSVC OR NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
		message(FATAL_ERROR "LUAEMBED_LUA_PGO: supported with GCC and Clang only")
	endif()
	file(TO_CMAKE_PATH "${LUAEMBED_LUA_PGO_DIR}" LUA_PGO_DIR)
	if(LUA_PGO_MODE STREQUAL "GENERATE")
		# Every program linking Lua needs the profiling runtime. The profile
		# path is compiled into Lua's objects; an installed package links the
		# runtime without carrying this machine's build path.
		target_compile_options(${PROJECT_NAME} PRIVATE "-fprofile-generate=${LUA_PGO_DIR}")
		if(CMAKE_VERSION VERSION_LESS 3.13)
			target_link_libraries(${PROJECT_NAME} INTERFACE "$<BUILD_INTERFACE:-fprofile-generate=${LUA_PGO_DIR}>" "$<INSTALL_INTERFACE:-fprofile-generate>")
		else()
			target_link_options(${PROJECT_NAME} INTERFACE "$<BUILD_INTERFACE:-fprofile-generate=${LUA_PGO_DIR}>" "$<INSTALL_INTERFACE:-fprofile-generate>")
		endif()
	elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		# Clang reads one merged .profdata: merge whatever the runs left.
		set(LUA_PGO_PROFDATA "${LUA_PGO_DIR}/lua.profdata")
		file(GLOB LUA_PGO_RAW "${LUA_PGO_DIR}/*.profraw")
		if(LUA_PGO_RAW)
			get_filename_component(LUA_COMPILER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
			string(REGEX MATCH "^[0-9]+" LUA_CLANG_MAJOR "${CMAKE_CXX_COMPILER_VERSION}")
			find_program(LUAEMBED_LLVM_PROFDATA NAMES llvm-profdata llvm-profdata-${LUA_CLANG_MAJOR}
			             HINTS "${LUA_COMPILER_DIR}")
			if(NOT LUAEMBED_LLVM_PROFDATA)
				message(FATAL_ERROR "LUAEMBED_LUA_PGO=USE: llvm-profdata not found (set LUAEMBED_LLVM_PROFDATA)")
			endif()
			execute_process(COMMAND "${LUAEMBED_LLVM_PROFDATA}" merge "-output=${LUA_PGO_PROFDATA}" ${LUA_PGO_RAW}
			                RESULT_VARIABLE LUA_PGO_MERGE_RESULT)
			if(NOT LUA_PGO_MERGE_RESULT EQUAL 0)
				message(FATAL_ERROR "LUAEMBED_LUA_PGO=USE: llvm-profdata merge failed")
			endif()
		endif()
		if(NOT EXISTS "${LUA_PGO_PROFDATA}")
			message(FATAL_ERROR "LUAEMBED_LUA_PGO=USE: no profile in ${LUA_PGO_DIR}; "
			                    "build with GENERATE and run a workload first")
		endif()
		message(STATUS "Lua PGO: using ${LUA_PGO_PROFDATA}")
		target_compile_options(${PROJECT_NAME} PRIVATE "-fprofile-use=${LUA_PGO_PROFDATA}"
		                       -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
	else() # GCC
		file(GLOB_RECURSE LUA_PGO_GCDA "${LUA_PGO_DIR}/*.gcda")
		if(NOT LUA_PGO_GCDA)
			message(FATAL_ERROR "LUAEMBED_LUA_PGO=USE: no profile in ${LUA_PGO_DIR}; "
			                    "build with GENERATE and run a workload first")
		endif()
		message(STATUS "Lua PGO: using ${LUA_PGO_DIR}")
		# -fprofile-correction: counts from threaded hosts may be inexact.
		target_compile_options(${PROJECT_NAME} PRIVATE "-fprofile-use=${LUA_PGO_DIR}" -fprofile-correction)
		if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 9)
			# Files the workload never reached (lua.c helpers, unused libraries).
			target_compile_options(${PROJECT_NAME} PRIVATE -Wno-missing-profile)
		endif()
	endif()
endif()

# Consumers include <lua/lua.hpp>: the headers go to include/lua in the
# build tree.
set(LUA_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/include")
file(GLOB HEADER_FILES "${LUA_SRC_DIR}/*.h*")
file(MAKE_DIRECTORY "${LUA_INCLUDE_DIR}/lua")
file(COPY ${HEADER_FILES} DESTINATION "${LUA_INCLUDE_DIR}/lua")

target_include_directories(
	${PROJECT_NAME}
	INTERFACE
	$<BUILD_INTERFACE:${LUA_INCLUDE_DIR}>
	$<INSTALL_INTERFACE:include>
)

if(LUAEMBED_INSTALL)
	include(GNUInstallDirs)
	install(TARGETS ${PROJECT_NAME}
		EXPORT luaembedTargets
		ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
		LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
		RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	)
	# <lua/lua.hpp>: the headers land in include/lua of the prefix.
	install(DIRECTORY "${LUA_INCLUDE_DIR}/lua" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()

# Platform switches of luaconf.h. Each POSIX branch enables LUA_USE_DLOPEN
# (directly or via LUA_USE_LINUX / LUA_USE_MACOSX), without which require()
# of a C module fails with "dynamic libraries not enabled". QNX is UNIX in
# CMake, so it is tested first.
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
	target_compile_definitions(
		${PROJECT_NAME}
		PRIVATE
		LUA_USE_POSIX
		LUA_USE_DLOPEN # dlopen is in QNX's libc
		LUA_USE_READLINE
	)
elseif(APPLE)
	target_compile_definitions(
		${PROJECT_NAME}
		PRIVATE
		LUA_USE_MACOSX # POSIX + DLOPEN; dlopen is in libSystem
	)
elseif(UNIX)
	target_compile_definitions(
		${PROJECT_NAME}
		PRIVATE
		LUA_USE_LINUX
	)
endif()
# dlopen lives in libdl on glibc < 2.34 (e.g. Debian buster / GCC 8); empty
# where libc has it.
if(UNIX)
	target_link_libraries(${PROJECT_NAME} PUBLIC ${CMAKE_DL_LIBS})
endif()

# C modules on POSIX: a dlopen'd module leaves lua_* unresolved and binds it
# to the host executable's symbols, which the executable only exports with
# --export-dynamic (what ENABLE_EXPORTS adds on Linux). Handed to every
# executable linking Lua, in the build tree and from the installed package.
# macOS exports an executable's symbols without it; Windows uses lua.dll.
if(LUAEMBED_ENABLE_CMODULE_LOADING AND UNIX AND NOT APPLE)
	if(CMAKE_VERSION VERSION_LESS 3.13)
		target_link_libraries(${PROJECT_NAME} INTERFACE "-Wl,--export-dynamic")
	else()
		target_link_options(${PROJECT_NAME} INTERFACE "LINKER:--export-dynamic")
	endif()
endif()


# Force the public Lua API to C linkage even though we compile Lua as C++.
# This makes Lua-as-C++ binary-compatible with external C consumers — most
# importantly LuaRocks-installed C modules, which include lua.hpp / extern "C"
# wrappers and expect to find unmangled symbols like 'lua_settop'.
#
# Mechanism: a force-included header that runs BEFORE every Lua TU. It first
# includes luaconf.h (so its include guard fires and its LUA_API definition
# lands), then undef/redefines LUA_API and its aliases to be extern "C". The
# .c source's own later '#include "luaconf.h"' is then a no-op (guard hit),
# so our overrides survive into all subsequent declarations and definitions.
#
# When Lua is built as a DLL (LUA_BUILD_AS_DLL), the macros also need to
# carry __declspec(dllexport) inside the DLL build and __declspec(dllimport)
# everywhere else. The conditional below reconstructs that logic with the
# extra extern "C" wrap.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/lua_cxx_extern_c.h
"// Auto-generated. Force-included into every Lua TU when compiled as C++.
// Applied only to the lua target's own sources (PRIVATE compile option),
// so when LUA_BUILD_AS_DLL is set we are always on the export side.
// Consumers receive dllimport via luaconf.h's normal flow through lua.hpp.
#include \"luaconf.h\"
#ifdef __cplusplus
#  if defined(LUA_BUILD_AS_DLL)
#    define LUAEMBED_API_DECL extern \"C\" __declspec(dllexport)
#  else
#    define LUAEMBED_API_DECL extern \"C\"
#  endif
#  undef LUA_API
#  define LUA_API LUAEMBED_API_DECL
#  undef LUALIB_API
#  define LUALIB_API LUAEMBED_API_DECL
#  undef LUAMOD_API
#  define LUAMOD_API LUAEMBED_API_DECL
#endif
// Lua 5.4's luaconf.h defines these only when the including file has set
// LUA_CORE or LUA_LIB, which every Lua source does, but only after this
// header ran luaconf.h (its include guard then skips the second pass).
#if !defined(l_likely)
#  define l_likely(x) luai_likely(x)
#  define l_unlikely(x) luai_unlikely(x)
#endif
")

# luaconf.h lives in src/, so the include path must reach it for the
# force-include's '#include \"luaconf.h\"' to resolve.
target_include_directories(${PROJECT_NAME} PRIVATE ${LUA_SRC_DIR})

# MSVC is set for cl and clang-cl alike (the compiler id of clang-cl is
# Clang, but it takes cl's options, not -include).
if(MSVC)
	target_compile_options(${PROJECT_NAME} PRIVATE /FI${CMAKE_CURRENT_BINARY_DIR}/lua_cxx_extern_c.h)
else()
	target_compile_options(${PROJECT_NAME} PRIVATE -include${CMAKE_CURRENT_BINARY_DIR}/lua_cxx_extern_c.h)
endif()
