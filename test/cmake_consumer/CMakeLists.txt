# Consumer project for test/cmake_consumer.cmake.
#   -DMODE=package     find_package(luacpp) against an installed prefix
#   -DMODE=subproject  add_subdirectory(luacpp), with a consumer-owned `lua` target
cmake_minimum_required(VERSION 3.10)
project(luacpp_consumer CXX)

if(MODE STREQUAL "package")
	find_package(luacpp REQUIRED CONFIG)
else()
	# Must not collide with luacpp's Lua target.
	add_library(lua STATIC fake_lua.cpp)
	# Normal variables set before add_subdirectory must take effect on the
	# first configure, for an option() (CMP0077) and a set(CACHE) (CMP0126).
	# Both values differ from luacpp's subproject defaults.
	set(LUACPP_INSTALL ON)
	set(LUACPP_LUA_VERSION 5.4)
	add_subdirectory(${LUACPP_SOURCE_DIR} luacpp)
	foreach(t luacpp_test LuaExample_basics)
		if(TARGET ${t})
			message(FATAL_ERROR "luacpp built ${t} as a subproject")
		endif()
	endforeach()
	if(NOT EXISTS ${CMAKE_CURRENT_BINARY_DIR}/luacpp/luacppConfigVersion.cmake)
		message(FATAL_ERROR "set(LUACPP_INSTALL ON) before add_subdirectory was ignored")
	endif()
	get_target_property(luacpp_defs luacpp INTERFACE_COMPILE_DEFINITIONS)
	if(NOT "LUACPP_LUA_VERSION_NUM=504" IN_LIST luacpp_defs)
		message(FATAL_ERROR "set(LUACPP_LUA_VERSION 5.4) before add_subdirectory was ignored: ${luacpp_defs}")
	endif()
endif()

if(NOT TARGET luacpp::lua)
	message(FATAL_ERROR "luacpp::lua is missing (MODE=${MODE})")
endif()

add_executable(consumer main.cpp)
# luacpp::lua is linked through luacpp::luacpp anyway; named here to check
# that the documented target name exists in both modes.
target_link_libraries(consumer PRIVATE luacpp::luacpp luacpp::lua)
