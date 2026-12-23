# CI check for the Lua::File customization point (include/luaembed/File.hpp),
# run by the GCC 8 job: luaembed consumed as a subproject with
# ghc::filesystem::path injected and no stdc++fs, the way a consumer on a
# toolchain without std::filesystem (QNX 7.1) would do it. Builds and runs the
# regular test suite against the injected type.
cmake_minimum_required(VERSION 3.25) # FetchContent SYSTEM
project(luaembed_file_hook C CXX)

include(FetchContent)
set(GHC_FILESYSTEM_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(GHC_FILESYSTEM_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GHC_FILESYSTEM_WITH_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(ghc_filesystem
	GIT_REPOSITORY https://github.com/gulrak/filesystem.git
	GIT_TAG v1.5.14
	SYSTEM)
FetchContent_MakeAvailable(ghc_filesystem)

enable_testing()
set(LUAEMBED_BUILD_TESTS ON) # off by default for a subproject; CMP0077 lets this win
add_subdirectory(../.. luaembed)

target_compile_definitions(luaembed PUBLIC
	"LUAEMBED_FILE_HEADER=<ghc/filesystem.hpp>"
	LUAEMBED_FILE_TYPE=ghc::filesystem::path)
target_link_libraries(luaembed PUBLIC ghc_filesystem)
if(WIN32)
	# ghc includes <windows.h>; keep its min/max macros out of std::min/max.
	target_compile_definitions(luaembed PUBLIC NOMINMAX)
endif()
