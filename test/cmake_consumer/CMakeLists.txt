# Consumer project for test/cmake_consumer.cmake.
#   -DMODE=package     find_package(luaembed) against an installed prefix
#   -DMODE=subproject  add_subdirectory(luaembed), with a consumer-owned `lua` target
cmake_minimum_required(VERSION 3.10)
project(luaembed_consumer CXX)

if(MODE STREQUAL "package")
	find_package(luaembed REQUIRED CONFIG)
else()
	# Must not collide with luaembed's Lua target.
	add_library(lua STATIC fake_lua.cpp)
	# Normal variables set before add_subdirectory must take effect on the
	# first configure, for an option() (CMP0077) and a set(CACHE) (CMP0126).
	# Both values differ from luaembed's subproject defaults.
	set(LUAEMBED_INSTALL ON)
	set(LUAEMBED_LUA_VERSION 5.4)
	add_subdirectory(${LUAEMBED_SOURCE_DIR} luaembed)
	foreach(t luaembed_test LuaExample_basics)
		if(TARGET ${t})
			message(FATAL_ERROR "luaembed built ${t} as a subproject")
		endif()
	endforeach()
	if(NOT EXISTS ${CMAKE_CURRENT_BINARY_DIR}/luaembed/luaembedConfigVersion.cmake)
		message(FATAL_ERROR "set(LUAEMBED_INSTALL ON) before add_subdirectory was ignored")
	endif()
	get_target_property(luaembed_defs luaembed INTERFACE_COMPILE_DEFINITIONS)
	if(NOT "LUAEMBED_LUA_VERSION_NUM=504" IN_LIST luaembed_defs)
		message(FATAL_ERROR "set(LUAEMBED_LUA_VERSION 5.4) before add_subdirectory was ignored: ${luaembed_defs}")
	endif()
endif()

if(NOT TARGET luaembed::lua)
	message(FATAL_ERROR "luaembed::lua is missing (MODE=${MODE})")
endif()

add_executable(consumer main.cpp)
# luaembed::lua is linked through luaembed::luaembed anyway; named here to check
# that the documented target name exists in both modes.
target_link_libraries(consumer PRIVATE luaembed::luaembed luaembed::lua)
