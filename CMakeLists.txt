# The policy range sets every policy up to 3.31 to NEW where CMake knows it
# (older CMake ignores the upper bound). As a subproject this matters for
# CMP0077 and CMP0126: a parent's normal variable (set(LUAEMBED_... ) before
# add_subdirectory / FetchContent) then wins over option() and set(CACHE)
# already on the first configure.
cmake_minimum_required(VERSION 3.10...3.31)

# Top-level detection (PROJECT_IS_TOP_LEVEL needs CMake 3.21). Tests, examples
# and install rules default to ON only when luaembed is the top-level project,
# so a consumer using add_subdirectory / FetchContent gets just the library.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
	set(LUAEMBED_IS_TOP_LEVEL ON)
else()
	set(LUAEMBED_IS_TOP_LEVEL OFF)
endif()
option(LUAEMBED_BUILD_TESTS "Build luaembed's own tests (needs the googletest submodule)" ${LUAEMBED_IS_TOP_LEVEL})
# A parent project that install(EXPORT)s its own targets linking luaembed::luaembed
# needs this ON: the export set must contain luaembed and luaembed_lua.
option(LUAEMBED_INSTALL "Generate install rules and the CMake package config" ${LUAEMBED_IS_TOP_LEVEL})

# Off by default: favors the embedded/single-binary deployment model — no
# shared libraries to ship, one artifact to distribute. Turn on when scripts
# need to load C modules at runtime via require().
#
# Implications when ON:
#   POSIX:   Lua stays static. Every executable linking luaembed_lua gets
#            --export-dynamic (except on macOS, which exports by default) so
#            dlopen'd modules resolve lua_* against its exported symbols at
#            load time (extern/lua/CMakeLists.txt).
#   Windows: Lua is built as a SHARED library (lua.dll). The host EXE and
#            all C modules link against the import library; the DLL must
#            be deployed alongside the application. Windows PE/COFF has no
#            equivalent to POSIX's process-wide symbol table, so a single
#            shared Lua image is the only clean way to share state.
option(LUAEMBED_ENABLE_CMODULE_LOADING
       "Allow Lua scripts to require() compiled C modules at runtime" OFF)

# Off by default to keep the toolchain bar low (CMake 3.10 / C++17). Turning
# this on additionally builds a C++20 named-module surface for the library —
# consumers can then write `import luaembed;` instead of including individual
# headers. The static library and its headers stay authoritative; the module
# is a thin re-export wrapper. Requires CMake >= 3.28 and a compiler with
# C++20 module support (Clang 16+, GCC 14+, MSVC 17.5+).
option(LUAEMBED_BUILD_MODULE
       "Build the C++20 named module 'luaembed' alongside the static library" OFF)

# Quality gates, used by CI; all off by default so consumers building luaembed
# as a subproject are not affected by new compiler warnings.
option(LUAEMBED_WARNINGS_AS_ERRORS
       "Treat compiler warnings in luaembed's own targets as errors" OFF)
# AddressSanitizer + UndefinedBehaviorSanitizer for every target (Lua and
# googletest included: a sanitizer only sees reliably what it instrumented).
# UBSan findings abort instead of being printed and ignored.
option(LUAEMBED_SANITIZE "Build everything with ASan + UBSan (GCC/Clang) or ASan (MSVC)" OFF)
# Coverage instrumentation (GCC/Clang, --coverage) for gcovr reports.
option(LUAEMBED_COVERAGE "Build with coverage instrumentation (GCC/Clang)" OFF)
# Link-time optimization for Lua and luaembed: the compiler can inline across
# the binding/Lua boundary (host calls and bound methods 15-35 % faster).
# Off by default: an LTO static library holds compiler IR, not machine code,
# so an installed package links only with the same compiler version (MSVC)
# or LTO-aware tools (GCC/Clang). A subproject build shares the parent's
# toolchain and can turn it on.
option(LUAEMBED_ENABLE_LTO "Build Lua and luaembed with link-time optimization" OFF)
# Profile-guided optimization of Lua (GCC/Clang, docs/lua-pgo.md): build with
# GENERATE, run your own workload, reconfigure the same build directory with
# USE. A profile belongs to one compiler version and these sources, so none
# ships with luaembed.
set(LUAEMBED_LUA_PGO "" CACHE STRING "Profile-guided optimization of Lua: GENERATE or USE (GCC/Clang)")
set_property(CACHE LUAEMBED_LUA_PGO PROPERTY STRINGS "" GENERATE USE)
set(LUAEMBED_LUA_PGO_DIR "${CMAKE_BINARY_DIR}/lua-pgo" CACHE PATH
    "Where a GENERATE build writes and a USE build reads the Lua profile")

# Fails the configure if the toolchain cannot do LTO; needs an enabled
# language, so it runs where the targets are made, not here.
function(luaembed_require_lto)
	include(CheckIPOSupported)
	check_ipo_supported(RESULT supported OUTPUT reason)
	if(NOT supported)
		message(FATAL_ERROR "LUAEMBED_ENABLE_LTO: the toolchain does not support LTO: ${reason}")
	endif()
endfunction()

# The single source of luaembed's version is include/luaembed/detail/ProjectVersion.hpp
# (also read by Lua::LuaEmbedVersion); project() and the package version file
# take it from there.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/include/luaembed/detail/ProjectVersion.hpp
	LUAEMBED_VERSION_LINES REGEX "^#define LUAEMBED_VERSION_(MAJOR|MINOR|PATCH) [0-9]+$")
foreach(part MAJOR MINOR PATCH)
	string(REGEX REPLACE ".*#define LUAEMBED_VERSION_${part} ([0-9]+).*" "\\1"
		LUAEMBED_VERSION_${part} "${LUAEMBED_VERSION_LINES}")
endforeach()
# Before the flag handling below: project() enables the languages, so MSVC is
# known there and CMAKE_<LANG>_FLAGS already hold the toolchain's and the
# user's flags (CXXFLAGS, toolchain files) when the sanitizer and coverage
# flags are appended.
project(luaembed VERSION ${LUAEMBED_VERSION_MAJOR}.${LUAEMBED_VERSION_MINOR}.${LUAEMBED_VERSION_PATCH})

if(LUAEMBED_SANITIZE)
	if(MSVC)
		string(APPEND CMAKE_C_FLAGS " /fsanitize=address")
		string(APPEND CMAKE_CXX_FLAGS " /fsanitize=address")
	else()
		set(LUAEMBED_SANITIZE_FLAGS
			"-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer")
		string(APPEND CMAKE_C_FLAGS " ${LUAEMBED_SANITIZE_FLAGS}")
		string(APPEND CMAKE_CXX_FLAGS " ${LUAEMBED_SANITIZE_FLAGS}")
		string(APPEND CMAKE_EXE_LINKER_FLAGS " ${LUAEMBED_SANITIZE_FLAGS}")
		string(APPEND CMAKE_SHARED_LINKER_FLAGS " ${LUAEMBED_SANITIZE_FLAGS}")
	endif()
endif()

if(LUAEMBED_COVERAGE)
	if(MSVC)
		message(FATAL_ERROR "LUAEMBED_COVERAGE needs GCC or Clang")
	endif()
	# Atomic counters: tests run threads, and racy counters wrap negative.
	string(APPEND CMAKE_C_FLAGS " --coverage -fprofile-update=atomic")
	string(APPEND CMAKE_CXX_FLAGS " --coverage -fprofile-update=atomic")
	string(APPEND CMAKE_EXE_LINKER_FLAGS " --coverage")
	string(APPEND CMAKE_SHARED_LINKER_FLAGS " --coverage")
endif()

# Warning-as-error switch for luaembed's own targets (not Lua, not googletest).
function(luaembed_strict_warnings target)
	if(LUAEMBED_WARNINGS_AS_ERRORS)
		if(MSVC)
			target_compile_options(${target} PRIVATE /WX)
		else()
			target_compile_options(${target} PRIVATE -Werror)
		endif()
	endif()
endfunction()

# Lua version to build against: the matching tarball in extern/lua (the
# latest patch release of each supported minor version). Features only one
# version has are compile-time gated (LUAEMBED_HAS_* in detail/Config.hpp).
set(LUAEMBED_LUA_VERSION "5.5" CACHE STRING "Lua version to build against (5.4 or 5.5)")
set_property(CACHE LUAEMBED_LUA_VERSION PROPERTY STRINGS 5.4 5.5)
if(NOT LUAEMBED_LUA_VERSION MATCHES "^5\\.[45]$")
	message(FATAL_ERROR "LUAEMBED_LUA_VERSION must be 5.4 or 5.5 (got '${LUAEMBED_LUA_VERSION}')")
endif()
string(REPLACE "." "0" LUAEMBED_LUA_VERSION_NUM "${LUAEMBED_LUA_VERSION}") # 5.4 -> 504

if(LUAEMBED_ENABLE_CMODULE_LOADING)
	# Unify runtime artifacts in build/bin so that lua.dll, the test EXE
	# and any plugin DLL land in the same directory — required on Windows
	# for the loader to find lua.dll without PATH manipulation.
	set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
	set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endif()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/extern/lua) # CURRENT: luaembed may be a subproject

if(LUAEMBED_ENABLE_LTO)
	luaembed_require_lto()
	# Directory scope: luaembed and the tests, examples and benchmarks below
	# it, not the parent project's targets.
	set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
endif()
add_library(${PROJECT_NAME} STATIC)

# Use C++17
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_17)
file(
	GLOB_RECURSE
	SRC_FILES
	CONFIGURE_DEPENDS
	LIST_DIRECTORIES true
	${PROJECT_SOURCE_DIR}/src/*.cpp
)
target_sources(${PROJECT_NAME} PRIVATE ${SRC_FILES})

target_include_directories(
	${PROJECT_NAME}
	PRIVATE
	$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include/luaembed>
	INTERFACE
	$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
	$<INSTALL_INTERFACE:include>
)
add_library(luaembed::luaembed ALIAS ${PROJECT_NAME})
# Debug and Release installed into one prefix must not overwrite each other
# (the package config picks the matching one per configuration).
set_target_properties(${PROJECT_NAME} PROPERTIES DEBUG_POSTFIX d)

target_link_libraries(
	${PROJECT_NAME}
	PUBLIC
	luaembed_lua
)

# luaembed_fastpath.h (defined in luaembed_lua), for luaembed's own sources only.
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/extern/lua/fastpath)

# The headers do not include lua.h: they learn the Lua version from here.
target_compile_definitions(${PROJECT_NAME} PUBLIC LUAEMBED_LUA_VERSION_NUM=${LUAEMBED_LUA_VERSION_NUM})

# luaembed requires a complete C++17 standard library. Toolchains that keep
# std::filesystem in a separate library (GCC 8: stdc++fs) link it themselves;
# toolchains without one inject another Lua::File type (File.hpp). luaembed's
# own programs (tests, benchmarks, examples) link it here.
set(LUAEMBED_OWN_PROGRAM_LIBS)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
	set(LUAEMBED_OWN_PROGRAM_LIBS stdc++fs)
endif()

if(MSVC)
	target_compile_options(${PROJECT_NAME} PRIVATE /W4)
	# MSVC's default /EHsc implies /EHc — the compiler assumes extern "C"
	# functions never throw and skips unwind tables at their call sites.
	# Since Lua's public API is now declared extern "C" (so LuaRocks C
	# modules can link against us, see extern/lua/CMakeLists.txt) yet still
	# throws C++ exceptions on OOM under our C++-compiled Lua, those unwind
	# tables ARE required — otherwise local C++ destructors (notably the
	# Guard in State::anchorOwned) do not run when Lua throws.
	#
	# Appending /EHs after the default /EHsc makes MSVC honor the last /EH
	# flag, dropping the /EHc assumption.
	#
	# PUBLIC: luaembed's headers (binding trampolines, operator wrappers) are
	# compiled in the consumer's translation units and call the throwing Lua
	# API too. Under /EHsc with link-time code generation MSVC then drops the
	# handlers around those calls: a Lua error raised in a bound function
	# crashed (access violation) instead of reaching pcall.
	target_compile_options(${PROJECT_NAME} PUBLIC $<$<COMPILE_LANGUAGE:CXX>:/EHs>)
else()
	target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra)
endif()
luaembed_strict_warnings(${PROJECT_NAME})

if(LUAEMBED_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/extern/googletest/CMakeLists.txt)
	set(BUILD_GMOCK OFF)
	set(INSTALL_GTEST OFF)
	if(MSVC) # cl and clang-cl
		set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
		set(gtest_disable_pthreads ON) # there is a bug in cmake version >= 3.23 which detects pthreads in windows
	endif()
	add_subdirectory(extern/googletest)
	enable_testing()
	include_directories(${gtest_SOURCE_DIR}/include ${gtest_SOURCE_DIR})
	add_executable(${PROJECT_NAME}_test)

	file(
		GLOB_RECURSE
		TEST_SRC_FILES
		CONFIGURE_DEPENDS
		LIST_DIRECTORIES true
		${PROJECT_SOURCE_DIR}/test/*.cpp
	)
	# module_consumer.cpp uses `import luaembed;` and only compiles as a
	# C++20 module consumer — it has no business in the gtest exe, which
	# is plain C++17 header-based code.
	list(FILTER TEST_SRC_FILES EXCLUDE REGEX "module_consumer\\.cpp$")
	# test/cmake_consumer is a separate project (find_package smoke test)
	# with a main() of its own: linked in, it replaces gtest_main and the
	# test binary runs no test at all.
	list(FILTER TEST_SRC_FILES EXCLUDE REGEX "/test/cmake_consumer/")
	# test/compile_fail holds sources that must not compile (see below).
	list(FILTER TEST_SRC_FILES EXCLUDE REGEX "/test/compile_fail/")
	target_sources(${PROJECT_NAME}_test PRIVATE ${TEST_SRC_FILES})
	luaembed_strict_warnings(${PROJECT_NAME}_test)

	# Header self-containment: every public header must compile on its own
	# (one generated TU per header, including nothing else first).
	file(GLOB_RECURSE LUAEMBED_PUBLIC_HEADERS CONFIGURE_DEPENDS
		RELATIVE ${PROJECT_SOURCE_DIR}/include
		${PROJECT_SOURCE_DIR}/include/luaembed/*.hpp)
	set(LUAEMBED_HEADER_CHECK_SOURCES)
	foreach(header ${LUAEMBED_PUBLIC_HEADERS})
		string(MAKE_C_IDENTIFIER ${header} header_id)
		set(tu ${CMAKE_CURRENT_BINARY_DIR}/header_check/${header_id}.cpp)
		file(WRITE ${tu}.in "#include <${header}>\n")
		configure_file(${tu}.in ${tu} COPYONLY) # rewrites only on change
		list(APPEND LUAEMBED_HEADER_CHECK_SOURCES ${tu})
	endforeach()
	add_library(${PROJECT_NAME}_header_check OBJECT ${LUAEMBED_HEADER_CHECK_SOURCES})
	target_link_libraries(${PROJECT_NAME}_header_check PRIVATE ${PROJECT_NAME})
	luaembed_strict_warnings(${PROJECT_NAME}_header_check)
	add_dependencies(${PROJECT_NAME}_test ${PROJECT_NAME}_header_check)

	# Documentation snippets: every C++ block of README.md and docs/*.md must
	# compile (tools/doc_snippets.py; compiled only, never linked). Warnings
	# stay warnings: snippets show calls without using their results.
	if(NOT CMAKE_VERSION VERSION_LESS 3.12)
		find_package(Python3 COMPONENTS Interpreter QUIET)
	endif()
	if(Python3_Interpreter_FOUND)
		file(GLOB LUAEMBED_DOC_FILES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/docs/*.md)
		list(APPEND LUAEMBED_DOC_FILES ${PROJECT_SOURCE_DIR}/README.md
		                             ${PROJECT_SOURCE_DIR}/tools/doc_snippets.py)
		set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${LUAEMBED_DOC_FILES})
		execute_process(
			COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/doc_snippets.py
			        ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/doc_snippets
			RESULT_VARIABLE LUAEMBED_DOC_SNIPPETS_RESULT)
		if(NOT LUAEMBED_DOC_SNIPPETS_RESULT EQUAL 0)
			message(FATAL_ERROR "tools/doc_snippets.py failed")
		endif()
		file(GLOB LUAEMBED_DOC_SNIPPET_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/doc_snippets/*.cpp)
		add_library(${PROJECT_NAME}_doc_snippets OBJECT ${LUAEMBED_DOC_SNIPPET_SOURCES})
		target_link_libraries(${PROJECT_NAME}_doc_snippets PRIVATE ${PROJECT_NAME})
		add_dependencies(${PROJECT_NAME}_test ${PROJECT_NAME}_doc_snippets)
	else()
		message(STATUS "luaembed: Python 3 not found, documentation snippets are not compiled")
	endif()

	target_link_libraries(
		${PROJECT_NAME}_test
		PRIVATE
		${PROJECT_NAME}
		gtest
		gtest_main
		${LUAEMBED_OWN_PROGRAM_LIBS}
	)

	# Absolute path to the directory holding Lua test-fixture files
	# (valid.lua / syntax_error.lua / runtime_error.lua, consumed by
	# FileLoadingTest). Resolved at configure time so tests can be invoked
	# from any working directory.
	target_compile_definitions(${PROJECT_NAME}_test PRIVATE
		LUAEMBED_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test/data"
		LUAEMBED_TEST_PROJECT_VERSION="${PROJECT_VERSION}" # VersionTest
	)

	# Discovery runs the test binary after the build, impossible for a foreign
	# architecture; a cross build registers the binary as one test instead.
	if(NOT CMAKE_CROSSCOMPILING)
		include(GoogleTest)
		gtest_discover_tests(${PROJECT_NAME}_test)
	endif()

	add_test(NAME ${PROJECT_NAME}_test COMMAND ${PROJECT_NAME}_test)

	# Compile-fail checks: each variant is a target outside the default build;
	# its test builds it and passes when the build fails with the expected
	# static_assert. The controls must build.
	# (name|source|definition|expected message; none: a control that must build)
	set(LUAEMBED_COMPILE_FAIL_VARIANTS
		"const_char_ptr|WritableStringMember|LUAEMBED_MEMBER_TYPE=const char*|keep a pointer into a Lua string"
		"char_ptr|WritableStringMember|LUAEMBED_MEMBER_TYPE=char*|keep a pointer into a Lua string"
		"string_view|WritableStringMember|LUAEMBED_MEMBER_TYPE=std::string_view|keep a pointer into a Lua string"
		"string_control|WritableStringMember|LUAEMBED_MEMBER_TYPE=std::string|"
		"describe_missing|Describe|LUAEMBED_CASE=NO_DESCRIPTION|no Lua::Describe<T>"
		"describe_members|Describe|LUAEMBED_CASE=MISSPELLED_MEMBERS|static void members"
		"describe_base_member|Describe|LUAEMBED_CASE=MEMBER_OF_A_BASE|not a member of the bound class itself"
		"describe_control|Describe|LUAEMBED_CASE=CONTROL|")
	foreach(variant ${LUAEMBED_COMPILE_FAIL_VARIANTS})
		string(REPLACE "|" ";" parts "${variant}")
		list(GET parts 0 cf_name)
		list(GET parts 1 cf_source)
		list(GET parts 2 cf_definition)
		list(GET parts 3 cf_expect)
		set(cf_target ${PROJECT_NAME}_compile_fail_${cf_name})
		add_library(${cf_target} OBJECT EXCLUDE_FROM_ALL
			${PROJECT_SOURCE_DIR}/test/compile_fail/${cf_source}.cpp)
		target_link_libraries(${cf_target} PRIVATE ${PROJECT_NAME})
		target_compile_definitions(${cf_target} PRIVATE "${cf_definition}")
		add_test(NAME ${cf_target}
			COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ${cf_target} --config $<CONFIG>)
		# One build at a time in the shared build tree.
		set_tests_properties(${cf_target} PROPERTIES RESOURCE_LOCK luaembed_build_tree)
		if(cf_expect)
			set_tests_properties(${cf_target} PROPERTIES PASS_REGULAR_EXPRESSION "${cf_expect}")
		endif()
	endforeach()

	# C-linkage smoke check: a pure-C TU that includes lua.h and links
	# against the lua target. Builds only if Lua's public API exports
	# C-linkage symbols — the contract LuaRocks-installed C modules
	# depend on. Regression guard for the extern "C" force-include in
	# extern/lua/CMakeLists.txt.
	if(EXISTS ${PROJECT_SOURCE_DIR}/test/c_linkage_check.c)
		add_executable(${PROJECT_NAME}_c_linkage_check test/c_linkage_check.c)
		target_link_libraries(${PROJECT_NAME}_c_linkage_check PRIVATE luaembed_lua)
		add_test(NAME LuaCApi.LinkageAndRoundtrip
		         COMMAND ${PROJECT_NAME}_c_linkage_check)
	endif()

	# Installed-package and subproject consumption (own `lua` target, no
	# tests/examples built, find_package(luaembed) against an install).
	if(LUAEMBED_INSTALL AND NOT CMAKE_CROSSCOMPILING)
		# The consumer uses this build's compilers and linker flags: the
		# installed libs may carry sanitizer or coverage instrumentation.
		# Visual Studio generators pick the compiler themselves.
		set(consumer_compilers "")
		if(NOT CMAKE_GENERATOR MATCHES "Visual Studio")
			set(consumer_compilers -DC_COMPILER=${CMAKE_C_COMPILER}
			                       -DCXX_COMPILER=${CMAKE_CXX_COMPILER})
		endif()
		add_test(NAME Cmake.Consumer
		         COMMAND ${CMAKE_COMMAND}
		                 -DBUILD_DIR=${CMAKE_BINARY_DIR}
		                 -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
		                 -DWORK_DIR=${CMAKE_BINARY_DIR}/cmake_consumer
		                 -DBUILD_TYPE=$<CONFIG>
		                 ${consumer_compilers}
		                 "-DLINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
		                 -P ${PROJECT_SOURCE_DIR}/test/cmake_consumer.cmake)
	endif()

	# Build the bundled UUID plugin used as the require()-based smoke
	# test. Only wired up when LUAEMBED_ENABLE_CMODULE_LOADING is ON —
	# without it there is no plugin loading mechanism to exercise.
	if(LUAEMBED_ENABLE_CMODULE_LOADING AND EXISTS ${PROJECT_SOURCE_DIR}/plugins/uuid/CMakeLists.txt)
		add_subdirectory(plugins/uuid)
		# No ENABLE_EXPORTS here on purpose: the test EXE relies on the
		# --export-dynamic that luaembed_lua hands to every consumer on POSIX
		# (extern/lua/CMakeLists.txt), so the UUID test also covers that.
		target_compile_definitions(${PROJECT_NAME}_test PRIVATE
			LUAEMBED_UUID_MODULE_DIR="$<TARGET_FILE_DIR:uuid_module>"
			LUAEMBED_HAVE_UUID_MODULE
		)
		add_dependencies(${PROJECT_NAME}_test uuid_module)
	endif()
elseif(LUAEMBED_BUILD_TESTS)
	message("No test project configured")
endif()

if(LUAEMBED_BUILD_MODULE)
	# Module support in CMake is a moving target; 3.28 is the first version
	# that handles CXX_MODULES FILE_SETs in a portable way.
	if(CMAKE_VERSION VERSION_LESS "3.28")
		message(FATAL_ERROR "LUAEMBED_BUILD_MODULE requires CMake 3.28 or newer "
		                    "(detected ${CMAKE_VERSION}).")
	endif()

	add_library(${PROJECT_NAME}_module STATIC)
	set_target_properties(${PROJECT_NAME}_module PROPERTIES
		CXX_STANDARD 20
		CXX_STANDARD_REQUIRED ON
		CXX_EXTENSIONS OFF
		CXX_SCAN_FOR_MODULES ON
	)
	target_sources(${PROJECT_NAME}_module
		PUBLIC FILE_SET CXX_MODULES FILES
		${CMAKE_CURRENT_SOURCE_DIR}/module/luaembed.cppm
	)
	# Re-exports the public headers — link against the static library so the
	# module surface ends up with the same symbol set consumers would get
	# from #include.
	target_link_libraries(${PROJECT_NAME}_module PUBLIC ${PROJECT_NAME})

	add_library(luaembed::module ALIAS ${PROJECT_NAME}_module)

	# Consumer-side smoke test: a separate TU that reaches the library only
	# through `import luaembed;` (no header includes). Validates that the
	# module surface actually resolves at link/run time — building the
	# `.cppm` itself only verifies the module definition is parseable.
	if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test/module_consumer.cpp)
		add_executable(${PROJECT_NAME}_module_consumer
		               ${CMAKE_CURRENT_SOURCE_DIR}/test/module_consumer.cpp)
		set_target_properties(${PROJECT_NAME}_module_consumer PROPERTIES
			CXX_STANDARD 20
			CXX_STANDARD_REQUIRED ON
			CXX_EXTENSIONS OFF
			CXX_SCAN_FOR_MODULES ON
		)
		target_link_libraries(${PROJECT_NAME}_module_consumer
		                      PRIVATE luaembed::module)
		# enable_testing() may already have been called by the googletest
		# block above, but is idempotent — call it unconditionally so the
		# module smoke test runs even when the googletest submodule is absent.
		enable_testing()
		add_test(NAME Module.ConsumerSmokeTest
		         COMMAND ${PROJECT_NAME}_module_consumer)
	endif()
endif()

option(LUAEMBED_BUILD_BENCHMARKS "Build microbenchmarks under bench/ (measure in Release)" OFF)
if(LUAEMBED_BUILD_BENCHMARKS)
	file(GLOB bench_dirs RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/bench ${CMAKE_CURRENT_SOURCE_DIR}/bench/*)
	foreach(bench ${bench_dirs})
		file(GLOB bench_src "${CMAKE_CURRENT_SOURCE_DIR}/bench/${bench}/*.cpp")
		if(bench_src)
			add_executable(${PROJECT_NAME}_bench_${bench} ${bench_src})
			target_link_libraries(${PROJECT_NAME}_bench_${bench} PRIVATE ${PROJECT_NAME} luaembed_lua
			                      ${LUAEMBED_OWN_PROGRAM_LIBS})
		endif()
	endforeach()
endif()

# Formerly BUILD_EXAMPLES, which clashed with a parent project's option of
# that name. The old spelling is still honoured, but only at top level.
set(_luaembed_examples_default ${LUAEMBED_IS_TOP_LEVEL})
if(LUAEMBED_IS_TOP_LEVEL AND DEFINED BUILD_EXAMPLES)
	set(_luaembed_examples_default ${BUILD_EXAMPLES})
endif()
option(LUAEMBED_BUILD_EXAMPLES "Build examples" ${_luaembed_examples_default})
if(LUAEMBED_BUILD_EXAMPLES)
	SET (EXAMPLEDIR ${CMAKE_CURRENT_SOURCE_DIR}/examples)
	find_package(Threads REQUIRED) # examples/untrusted

	# Get a list of all subdirectories
	file(GLOB children RELATIVE ${EXAMPLEDIR} ${EXAMPLEDIR}/*)
	foreach(child ${children})
		if(IS_DIRECTORY ${EXAMPLEDIR}/${child})
			SET (EXENAME LuaExample_${child})
			file(GLOB src_files "${EXAMPLEDIR}/${child}/*.cpp")
			if(src_files)
				add_executable(${EXENAME} ${src_files})
				target_link_libraries(
					${EXENAME}
					PRIVATE
					${PROJECT_NAME}
					${LUAEMBED_OWN_PROGRAM_LIBS}
					Threads::Threads
				)
				# Each one returns 0 only if it did what it shows.
				if(LUAEMBED_BUILD_TESTS)
					add_test(NAME Example.${child} COMMAND ${EXENAME})
				endif()
				file(GLOB lua_files "${EXAMPLEDIR}/${child}/*.lua")
				foreach(lf ${lua_files})
					add_custom_command(TARGET ${EXENAME} POST_BUILD
						COMMAND ${CMAKE_COMMAND} -E copy_if_different
						${lf} $<TARGET_FILE_DIR:${EXENAME}>)
				endforeach()
			endif()
		endif()
	endforeach()
endif()

if(LUAEMBED_INSTALL)
	include(GNUInstallDirs)
	include(CMakePackageConfigHelpers)

	# The Lua target (extern/lua) joins the same export set: luaembed's link
	# interface refers to it.
	install(TARGETS ${PROJECT_NAME}
		EXPORT luaembedTargets
		ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
		LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
		RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
	)
	install(DIRECTORY ${PROJECT_SOURCE_DIR}/include/luaembed
		DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
	install(EXPORT luaembedTargets
		NAMESPACE luaembed::
		DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/luaembed)

	file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/luaembedConfig.cmake
"include(\"\${CMAKE_CURRENT_LIST_DIR}/luaembedTargets.cmake\")
")
	# Lua 5.5 and 5.4 builds are not interchangeable; no SameMajorVersion
	# statement about them, the version is luaembed's own.
	write_basic_package_version_file(
		${CMAKE_CURRENT_BINARY_DIR}/luaembedConfigVersion.cmake
		VERSION ${PROJECT_VERSION}
		COMPATIBILITY AnyNewerVersion)
	install(FILES
		${CMAKE_CURRENT_BINARY_DIR}/luaembedConfig.cmake
		${CMAKE_CURRENT_BINARY_DIR}/luaembedConfigVersion.cmake
		DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/luaembed)
endif()
