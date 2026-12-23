# Run as: cmake -DBUILD_DIR=<luaembed build dir> -DSOURCE_DIR=<luaembed source dir>
#               [-DC_COMPILER=<cc> -DCXX_COMPILER=<c++>] [-DLINKER_FLAGS=<flags>]
#               -DWORK_DIR=<scratch> -P cmake_consumer.cmake
# Installs luaembed into a scratch prefix and builds the consumer twice: via
# find_package and via add_subdirectory (next to a foreign `lua` target).
file(REMOVE_RECURSE ${WORK_DIR})
function(run)
	execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc)
	if(NOT rc EQUAL 0)
		message(FATAL_ERROR "failed: ${ARGN}")
	endif()
endfunction()

# Multi-config generators (Visual Studio) ignore CMAKE_BUILD_TYPE; the config
# must be passed to install and build, or the consumer is built as Debug
# against Release libs (runtime library mismatch).
set(config "")
if(BUILD_TYPE)
	set(config --config ${BUILD_TYPE})
endif()
run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${WORK_DIR}/prefix ${config})
# The installed static libs carry the main build's instrumentation (sanitizers,
# --coverage), so the consumer links with the same compiler and linker flags.
set(extra "-DCMAKE_EXE_LINKER_FLAGS=${LINKER_FLAGS}")
if(C_COMPILER)
	list(APPEND extra -DCMAKE_C_COMPILER=${C_COMPILER} -DCMAKE_CXX_COMPILER=${CXX_COMPILER})
endif()
foreach(mode package subproject)
	set(b ${WORK_DIR}/${mode})
	run(${CMAKE_COMMAND} -S ${SOURCE_DIR}/test/cmake_consumer -B ${b}
		-DMODE=${mode} -DLUAEMBED_SOURCE_DIR=${SOURCE_DIR}
		-DCMAKE_PREFIX_PATH=${WORK_DIR}/prefix
		-DCMAKE_BUILD_TYPE=${BUILD_TYPE} ${extra})
	run(${CMAKE_COMMAND} --build ${b} ${config})
	file(GLOB_RECURSE exe ${b}/consumer ${b}/consumer.exe)
	list(GET exe 0 exe)
	# With LUAEMBED_ENABLE_CMODULE_LOADING=ON on Windows, Lua is a DLL; Windows
	# has no rpath, so it must sit next to the executable to be found.
	get_filename_component(exe_dir ${exe} DIRECTORY)
	file(GLOB_RECURSE dlls ${WORK_DIR}/prefix/bin/*.dll ${b}/*.dll)
	foreach(dll ${dlls})
		get_filename_component(dll_dir ${dll} DIRECTORY)
		if(NOT dll_dir STREQUAL exe_dir)
			file(COPY ${dll} DESTINATION ${exe_dir})
		endif()
	endforeach()
	run(${exe})
endforeach()
