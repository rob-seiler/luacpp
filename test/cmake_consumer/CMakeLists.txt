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
	add_subdirectory(${LUACPP_SOURCE_DIR} luacpp)
	foreach(t luacpp_test LuaExample_basics)
		if(TARGET ${t})
			message(FATAL_ERROR "luacpp built ${t} as a subproject")
		endif()
	endforeach()
endif()

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE luacpp::luacpp)
