# Run as: cmake -DBUILD_DIR=<luacpp build dir> -DSOURCE_DIR=<luacpp source dir>
#               [-DCOVERAGE=ON]
#               -DWORK_DIR=<scratch> -P cmake_consumer.cmake
# Installs luacpp into a scratch prefix and builds the consumer twice: via
# find_package and via add_subdirectory (next to a foreign `lua` target).
file(REMOVE_RECURSE ${WORK_DIR})
function(run)
	execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc)
	if(NOT rc EQUAL 0)
		message(FATAL_ERROR "failed: ${ARGN}")
	endif()
endfunction()

run(${CMAKE_COMMAND} --install ${BUILD_DIR} --prefix ${WORK_DIR}/prefix)
# The installed static libs are built with --coverage in a coverage build, so
# the consumer needs the gcov runtime at link time.
set(extra "")
if(COVERAGE)
	set(extra -DCMAKE_EXE_LINKER_FLAGS=--coverage)
endif()
foreach(mode package subproject)
	set(b ${WORK_DIR}/${mode})
	run(${CMAKE_COMMAND} -S ${SOURCE_DIR}/test/cmake_consumer -B ${b}
		-DMODE=${mode} -DLUACPP_SOURCE_DIR=${SOURCE_DIR}
		-DCMAKE_PREFIX_PATH=${WORK_DIR}/prefix
		-DCMAKE_BUILD_TYPE=${BUILD_TYPE} ${extra})
	run(${CMAKE_COMMAND} --build ${b})
	file(GLOB_RECURSE exe ${b}/consumer ${b}/consumer.exe)
	list(GET exe 0 exe)
	run(${exe})
endforeach()
