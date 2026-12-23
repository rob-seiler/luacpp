# luacpp vs sol2 vs LuaBridge3 vs LuaBridge: LuaBridge3's benchmark suite
# (unmodified) plus benchmark_luacpp.cpp, all against the same Lua: luacpp's
# luacpp_lua (5.4, compiled as C++).
#
#   cmake -S comparison -B build-compare -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-compare
cmake_minimum_required(VERSION 3.16)
project(luacpp_comparison CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()

include(FetchContent)

set(LUACPP_LUA_VERSION "5.4" CACHE STRING "" FORCE)
add_subdirectory(.. luacpp)

set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(googlebenchmark
	GIT_REPOSITORY https://github.com/google/benchmark.git
	GIT_TAG 5e7311a30ab72bd26fc6384bf13ac1870135c644) # v1.8.4
FetchContent_MakeAvailable(googlebenchmark)

# Sources only: nothing of these is configured.
FetchContent_Declare(luabridge3
	GIT_REPOSITORY https://github.com/kunitoki/LuaBridge3.git
	GIT_TAG 7b5bd5c909b391bbbbead7c94f58f807460b540a) # 3.0-rc16
FetchContent_Declare(sol2
	GIT_REPOSITORY https://github.com/ThePhD/sol2.git
	GIT_TAG e24392e9718f0616cfbba86005622a419d2f0c5d) # v3.5.0
FetchContent_Declare(luabridge_vanilla
	GIT_REPOSITORY https://github.com/vinniefalco/LuaBridge.git
	GIT_TAG ade28532d998ada20048db7f5a649acaf66a4532) # master, 2025-10
foreach(dep luabridge3 sol2 luabridge_vanilla)
	FetchContent_GetProperties(${dep})
	if(NOT ${dep}_POPULATED)
		FetchContent_Populate(${dep})
	endif()
endforeach()

set(LB3_BENCH "${luabridge3_SOURCE_DIR}/Benchmarks")
# <lua.hpp> for sol2; the others include <lua/lua.hpp> through the shim.
get_target_property(LUA_BINARY_DIR luacpp_lua BINARY_DIR)

function(add_comparison name source)
	add_executable(${name} ${source} "${LB3_BENCH}/benchmark_common.cpp")
	target_include_directories(${name} PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/shim"
		"${LB3_BENCH}"
		"${LUA_BINARY_DIR}/include/lua")
	target_compile_definitions(${name} PRIVATE LUABRIDGE_BENCHMARK_LUA54=1 LUABRIDGE_TEST_LUA_VERSION=504)
	target_link_libraries(${name} PRIVATE luacpp_lua benchmark::benchmark benchmark::benchmark_main)
endfunction()

# luacpp has no safety switches: one build.
add_comparison(bench_luacpp benchmark_luacpp.cpp)
target_link_libraries(bench_luacpp PRIVATE luacpp::luacpp)

# sol2 as shipped, and with every safety check (LuaBridge3's suite builds
# sol2 with SOL_ALL_SAFETIES_ON and SOL_NO_EXCEPTIONS). Lua is C++ here,
# so exceptions pass through it (its API is still extern "C": no
# SOL_USING_CXX_LUA).
foreach(variant default safe)
	add_comparison(bench_sol2_${variant} "${LB3_BENCH}/benchmark_sol3.cpp")
	target_include_directories(bench_sol2_${variant} PRIVATE "${sol2_SOURCE_DIR}/include")
	target_compile_definitions(bench_sol2_${variant} PRIVATE SOL_EXCEPTIONS_SAFE_PROPAGATION=1)
endforeach()
target_compile_definitions(bench_sol2_safe PRIVATE SOL_ALL_SAFETIES_ON=1)

# LuaBridge3 as shipped (stack checks on), and with strict conversions.
foreach(variant default strict)
	add_comparison(bench_luabridge3_${variant} "${LB3_BENCH}/benchmark_luabridge3.cpp")
	target_include_directories(bench_luabridge3_${variant} PRIVATE "${luabridge3_SOURCE_DIR}/Source")
endforeach()
target_compile_definitions(bench_luabridge3_strict PRIVATE LUABRIDGE_STRICT_STACK_CONVERSIONS=1)

add_comparison(bench_luabridge "${LB3_BENCH}/benchmark_luabridge.cpp")
target_include_directories(bench_luabridge PRIVATE "${luabridge_vanilla_SOURCE_DIR}/Source")
