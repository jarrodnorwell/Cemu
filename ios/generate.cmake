# Generates CemuCore.xcodeproj with identifiers that never change.
#
#   cmake -P ios/generate.cmake                      (into <Cemu>/build)
#   cmake -DBUILD_DIR=/some/dir -P ios/generate.cmake
#
# CMake gives the framework product a new random identifier every time it writes the project. The host project stores that
# identifier when CemuCore.framework is added to a target, so after a plain "cmake -G Xcode" the host silently stops linking
# the framework and reports undefined CemuEmulator symbols.
cmake_minimum_required(VERSION 3.25)

set(_product_id "CE3000000000000000000001")

if(NOT BUILD_DIR)
	get_filename_component(BUILD_DIR "${CMAKE_CURRENT_LIST_DIR}/../build" ABSOLUTE)
endif()
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE)

execute_process(
	COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}" -B "${BUILD_DIR}" -G Xcode
	RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
	message(FATAL_ERROR "Generating the project failed, see above")
endif()

set(_file "${BUILD_DIR}/CemuCore.xcodeproj/project.pbxproj")
file(READ "${_file}" _project)
if(NOT _project MATCHES "productReference = ([0-9A-F]+) /\\* CemuCore \\*/")
	message(FATAL_ERROR "CemuCore.framework not found in ${_file}")
endif()
set(_old_id "${CMAKE_MATCH_1}")
string(REPLACE "${_old_id}" "${_product_id}" _project "${_project}")
# CMake names the binary inside the framework as the product. Xcode's own projects name the framework.
string(REGEX REPLACE "path = \"?CemuCore\\.framework/CemuCore\"?;" "path = CemuCore.framework;" _project "${_project}")
file(WRITE "${_file}" "${_project}")
message(STATUS "Generated ${BUILD_DIR}/CemuCore.xcodeproj")
