# Cemu core for iOS / iPadOS
#
# Generates an Xcode project containing one embeddable product, CemuCore.framework:
# the Cemu emulator core (Metal renderer only) plus an Objective-C++ bridge, no UI.
#
#   cmake -P ios/generate.cmake
#
# Then drag build/CemuCore.xcodeproj into the host project. See README.md.

cmake_minimum_required(VERSION 3.25)

# Everything that must be known before project() so that compiler detection works for iOS.
set(CMAKE_SYSTEM_NAME iOS CACHE STRING "")
set(CMAKE_OSX_SYSROOT iphoneos CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET 16.5 CACHE STRING "Minimum iOS version")
set(CMAKE_CONFIGURATION_TYPES "Debug;Release" CACHE STRING "")
# Feature checks only compile, they never link or sign an app.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Device only, so keep absolute paths between the static libraries free of Xcode variables.
set_property(GLOBAL PROPERTY XCODE_EMIT_EFFECTIVE_PLATFORM_NAME OFF)

project(CemuCore VERSION 1.0 LANGUAGES C CXX OBJC OBJCXX ASM)

if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
	message(WARNING "This project is meant to be generated with -G Xcode")
endif()
if(NOT CMAKE_OSX_SYSROOT MATCHES "[iI][pP]hone[oO][sS]")
	message(FATAL_ERROR "Only physical devices are supported: the recompiler and the 6 GB address space reservation do not work in the simulator.")
endif()

get_filename_component(CEMU_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
if(NOT EXISTS "${CEMU_ROOT}/src/Cafe/CMakeLists.txt")
	message(FATAL_ERROR "The ios folder must be placed inside the Cemu source tree (expected ${CEMU_ROOT}/src)")
endif()
file(STRINGS "${CEMU_ROOT}/src/util/helpers/helpers.cpp" _patched REGEX "CEMU_PLATFORM_IOS")
if(NOT _patched)
	message(FATAL_ERROR "The Cemu sources in ${CEMU_ROOT}/src are unpatched. Apply the complete iOS patch, not only its ios folder.")
endif()

option(CEMU_IOS_OPTIMIZE_DEBUG "Compile with -O2 in the Debug configuration too (unoptimised builds are unusably slow)" ON)
option(CEMU_IOS_LTO "Link time optimisation in Release" OFF)
set(CEMU_IOS_SUFFIX "-cemu" CACHE STRING "Appended to the product name of every library built by this project")
set(CEMU_IOS_BUNDLE_ID "info.cemu.CemuCore" CACHE STRING "Bundle identifier of CemuCore.framework")
set(CEMU_IOS_VERSION_HASH "ios" CACHE STRING "Version string shown by the core and used in its shader cache")

# ---------------------------------------------------------------------------
# Settings shared by the dependencies, Cemu and the framework
# ---------------------------------------------------------------------------
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

# No ZERO_CHECK target: the host project should never have to re-run CMake.
set(CMAKE_SUPPRESS_REGENERATION ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

set(CMAKE_XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
set(CMAKE_XCODE_ATTRIBUTE_SUPPORTED_PLATFORMS "iphoneos")
set(CMAKE_XCODE_ATTRIBUTE_ENABLE_BITCODE "NO")
set(CMAKE_XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_WEAK "YES")
# The host signs the framework when it embeds it.
set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO")
set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED "NO")
set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "")
set(CMAKE_XCODE_ATTRIBUTE_GCC_INLINES_ARE_PRIVATE_EXTERN "YES")
set(CMAKE_XCODE_ATTRIBUTE_GCC_SYMBOLS_PRIVATE_EXTERN "YES")
if(CEMU_IOS_OPTIMIZE_DEBUG)
	foreach(_lang C CXX OBJC OBJCXX)
		string(APPEND CMAKE_${_lang}_FLAGS_DEBUG " -O2")
	endforeach()
	set(CMAKE_XCODE_ATTRIBUTE_GCC_OPTIMIZATION_LEVEL[variant=Debug] "2")
endif()
if(CEMU_IOS_LTO)
	set(CMAKE_XCODE_ATTRIBUTE_LLVM_LTO[variant=Release] "YES_THIN")
endif()

include(cmake/Dependencies.cmake)

# ---------------------------------------------------------------------------
# Cemu
# ---------------------------------------------------------------------------
foreach(_off VULKAN OPENGL SDL HIDAPI LIBUSB DISCORD_RPC WXWIDGETS BLUEZ WAYLAND VCPKG)
	set(ENABLE_${_off} OFF)
endforeach()
set(ENABLE_METAL ON)
set(ENABLE_CUBEB ON)
set(CEMU_ARCHITECTURE arm64)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

add_compile_definitions(
	EMULATOR_HASH=${CEMU_IOS_VERSION_HASH}
	EMULATOR_VERSION_MAJOR=0
	EMULATOR_VERSION_MINOR=0
	EMULATOR_VERSION_PATCH=0
	ENABLE_METAL
	HAS_CUBEB=1
	$<$<NOT:$<CONFIG:Debug>>:NDEBUG>
)
add_compile_options(
	-Wno-multichar -Wno-invalid-offsetof -Wno-switch -Wno-ignored-attributes
	"$<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wno-deprecated-enum-enum-conversion>"
	"$<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wno-ambiguous-reversed-operator>"
)

# Called by Cemu's own CMake files. Upstream resolves the header against the top level source dir, which is ios/ here.
# CemuIOS.h comes first, so that every Cemu source file sees it without including it.
function(cemu_use_precompiled_header target_name)
	target_precompile_headers(${target_name} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/core/CemuIOS.h" "${CEMU_ROOT}/src/Common/precompiled.h")
endfunction()

# metal-cpp and rapidjson are header-only and included by several Cemu targets
include_directories("${metal-cpp_SOURCE_DIR}" "${rapidjson_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/core")

foreach(_dir Common gui Cafe Cemu config input audio util resource)
	add_subdirectory("${CEMU_ROOT}/src/${_dir}" "cemu/${_dir}")
endforeach()

# src/Common/CMakeLists.txt sets its precompiled header by itself
set_target_properties(CemuCommon PROPERTIES PRECOMPILE_HEADERS "")
cemu_use_precompiled_header(CemuCommon)

# Files of Cemu that are replaced as a whole, and additions. Everything in core/ belongs to iOS only.
function(cemu_replace_sources target_name)
	cmake_parse_arguments(PARSE_ARGV 1 _arg "" "" "REMOVE;ADD")
	get_target_property(_sources ${target_name} SOURCES)
	foreach(_file ${_arg_REMOVE})
		if(NOT _file IN_LIST _sources)
			message(FATAL_ERROR "${_file} is not part of ${target_name} in this version of Cemu")
		endif()
		list(REMOVE_ITEM _sources "${_file}")
	endforeach()
	list(TRANSFORM _arg_ADD PREPEND "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/core/")
	set_target_properties(${target_name} PROPERTIES SOURCES "${_sources};${_arg_ADD}")
endfunction()

cemu_replace_sources(CemuUtil
	REMOVE Fiber/FiberUnix.cpp
	ADD CemuIOS.h FiberIOS.cpp ThreadsIOS.cpp)
cemu_replace_sources(CemuCafe
	REMOVE
		HW/Latte/Renderer/MetalView.mm
		HW/Latte/Renderer/MetalView.h
		HW/Latte/Renderer/Metal/MetalLayer.mm
		HW/Latte/Renderer/Metal/MetalLayer.h
		HW/Latte/Renderer/Metal/MetalLayerHandle.cpp
	ADD CachedInterpreter.cpp CachedInterpreter.h MetalIOS.cpp MetalLayerHandleIOS.cpp PPCQuantize.h)
# The interpreter relies on signed integers wrapping around
target_compile_options(CemuCafe PRIVATE -fwrapv)

# Same as src/imgui/CMakeLists.txt, which only accepts Dear ImGui as a git submodule
add_library(imguiImpl STATIC
	"${CEMU_ROOT}/src/imgui/imgui_extension.cpp"
	"${CEMU_ROOT}/src/imgui/imgui_impl_metal.mm"
	"${imgui_SOURCE_DIR}/imgui.cpp"
	"${imgui_SOURCE_DIR}/imgui_draw.cpp"
	"${imgui_SOURCE_DIR}/imgui_tables.cpp"
	"${imgui_SOURCE_DIR}/imgui_widgets.cpp"
)
target_compile_definitions(imguiImpl PRIVATE IMGUI_IMPL_METAL_CPP)
target_include_directories(imguiImpl PUBLIC "${CEMU_ROOT}/src" "${imgui_SOURCE_DIR}")
target_link_libraries(imguiImpl PRIVATE CemuCommon CemuGui)
cemu_use_precompiled_header(imguiImpl)

set(CEMU_TARGETS CemuCommon CemuCafe CemuComponents CemuConfig CemuInput CemuAudio CemuUtil CemuResource imguiImpl)

# Upstream finds most third party headers through the shared include folder of vcpkg, without linking the libraries to the
# targets that use them. Here every library has its own folder, so give all Cemu targets access to all of them.
add_library(cemu_dependencies INTERFACE)
target_link_libraries(cemu_dependencies INTERFACE
	glm::glm fmt::fmt pugixml::pugixml ZLIB::ZLIB zstd::zstd png_static CURL::libcurl OpenSSL::SSL Boost::program_options)
foreach(_target ${CEMU_TARGETS})
	target_link_libraries(${_target} PRIVATE cemu_dependencies)
endforeach()

# ---------------------------------------------------------------------------
# CemuCore.framework
# ---------------------------------------------------------------------------
set(CEMU_PUBLIC_HEADERS
	bridge/include/CemuCore/CemuCore.h
	bridge/include/CemuCore/CemuEmulator.h
	bridge/include/CemuCore/CemuGame.h
	bridge/include/CemuCore/CemuInput.h
)
# The bridge is a static library of its own because Xcode puts <products folder>/include in front of every other header
# path. For the framework that is the host's products folder, which can contain other versions of the same libraries.
add_library(CemuBridge STATIC
	${CEMU_PUBLIC_HEADERS}
	bridge/CemuEmulator.mm
	bridge/CemuGame.mm
	bridge/CemuInput.mm
	bridge/CemuGame+Internal.h
	bridge/BridgeCore.cpp
	bridge/BridgeCore.h
	bridge/BridgeInput.cpp
	bridge/BridgeWindow.cpp
)
# No precompiled header here: the .cpp files include it themselves and the .mm files must not see it
set_source_files_properties(bridge/CemuEmulator.mm bridge/CemuGame.mm bridge/CemuInput.mm
	PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_include_directories(CemuBridge PRIVATE bridge bridge/include)
target_link_libraries(CemuBridge PRIVATE ${CEMU_TARGETS} CemuGui cemu_dependencies)

# Fixed identifier of the framework target, so that host projects can keep a dependency on it (see generate.cmake)
set(CemuCore_GUID_CMAKE "CE3000000000000000000002" CACHE INTERNAL "" FORCE)

# Xcode needs at least one source file in the framework itself
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/CemuCoreFramework.c" "extern int CemuCoreFrameworkUnused;\n")
add_library(CemuCore SHARED ${CEMU_PUBLIC_HEADERS} "${CMAKE_CURRENT_BINARY_DIR}/CemuCoreFramework.c")
set_target_properties(CemuCore PROPERTIES LINKER_LANGUAGE CXX)
# Load every Objective-C class of the bridge, nothing inside the framework refers to them
target_link_options(CemuCore PRIVATE -ObjC)

# Static libraries on Apple platforms are searched repeatedly by the linker, so order does not matter
target_link_libraries(CemuCore PRIVATE
	CemuBridge
	${CEMU_TARGETS} CemuGui
	cemu_dependencies
	"-framework Foundation"
	"-framework UIKit"
	"-framework Metal"
	"-framework MetalKit"
	"-framework QuartzCore"
	"-framework CoreGraphics"
	"-framework AVFoundation"
	"-framework AudioToolbox"
	"-framework CoreFoundation"
	"-framework CFNetwork"
	"-framework Security"
	"-framework SystemConfiguration"
)
# Only the Objective-C classes are visible, so nothing in here can collide with libraries linked by the host.
target_link_options(CemuCore PRIVATE "LINKER:-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/bridge/exports.txt")
set_property(TARGET CemuCore APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/bridge/exports.txt")

# Data files the core reads at runtime (default game profiles and the replacement system fonts)
set(CEMU_DATA_DIR "${CMAKE_CURRENT_BINARY_DIR}/CemuData")
file(COPY "${CEMU_ROOT}/bin/gameProfiles" DESTINATION "${CEMU_DATA_DIR}")
file(COPY "${CEMU_ROOT}/bin/resources/sharedFonts" DESTINATION "${CEMU_DATA_DIR}/resources")
target_sources(CemuCore PRIVATE "${CEMU_DATA_DIR}")
set_source_files_properties("${CEMU_DATA_DIR}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

set_target_properties(CemuCore PROPERTIES
	FRAMEWORK TRUE
	MACOSX_FRAMEWORK_IDENTIFIER "${CEMU_IOS_BUNDLE_ID}"
	MACOSX_FRAMEWORK_SHORT_VERSION_STRING "${PROJECT_VERSION}"
	MACOSX_FRAMEWORK_BUNDLE_VERSION "1"
	MACOSX_RPATH TRUE
	BUILD_WITH_INSTALL_NAME_DIR TRUE
	INSTALL_NAME_DIR "@rpath"
	PUBLIC_HEADER "${CEMU_PUBLIC_HEADERS}"
	XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${CEMU_IOS_BUNDLE_ID}"
	XCODE_ATTRIBUTE_DEFINES_MODULE "YES"
	XCODE_ATTRIBUTE_SKIP_INSTALL "YES"
	XCODE_ATTRIBUTE_MARKETING_VERSION "${PROJECT_VERSION}"
	XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "1"
	XCODE_ATTRIBUTE_ENABLE_USER_SCRIPT_SANDBOXING "NO"
	# Put the framework where the host project looks for products. When the host builds this project, Xcode points
	# BUILD_DIR at the host's DerivedData.
	XCODE_ATTRIBUTE_CONFIGURATION_BUILD_DIR "$(BUILD_DIR)/$(CONFIGURATION)$(EFFECTIVE_PLATFORM_NAME)"
)

# ---------------------------------------------------------------------------
# Product names
# ---------------------------------------------------------------------------
function(cemu_collect_targets out_var dir)
	get_property(_targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
	get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
	foreach(_subdir ${_subdirs})
		cemu_collect_targets(_sub "${_subdir}")
		list(APPEND _targets ${_sub})
	endforeach()
	set(${out_var} "${_targets}" PARENT_SCOPE)
endfunction()

# libfmt.a -> libfmt-cemu.a, and so on for every static library in the project
cemu_collect_targets(_all_targets "${CMAKE_CURRENT_SOURCE_DIR}")
set(_product_names "")
foreach(_target ${_all_targets})
	get_target_property(_type ${_target} TYPE)
	if(_type STREQUAL "OBJECT_LIBRARY")
		# LibreSSL collects its sources in object libraries first
		set_target_properties(${_target} PROPERTIES FOLDER "Dependencies" XCODE_ATTRIBUTE_PRODUCT_NAME "${_target}${CEMU_IOS_SUFFIX}")
	endif()
	if(NOT _type STREQUAL "STATIC_LIBRARY")
		continue()
	endif()
	get_target_property(_name ${_target} OUTPUT_NAME)
	if(NOT _name)
		set(_name ${_target})
	endif()
	# libpng and curl drop the platform prefix and put "lib" in the name themselves
	string(REGEX REPLACE "^lib" "" _name "${_name}")
	set_target_properties(${_target} PROPERTIES
		PREFIX "lib"
		OUTPUT_NAME "${_name}${CEMU_IOS_SUFFIX}"
		ARCHIVE_OUTPUT_NAME "${_name}${CEMU_IOS_SUFFIX}"
		DEBUG_POSTFIX ""
		VERSION "" SOVERSION ""
		ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
		XCODE_ATTRIBUTE_SKIP_INSTALL "YES"
		XCODE_ATTRIBUTE_GCC_WARN_INHIBIT_ALL_WARNINGS "YES"
	)
	if(_target IN_LIST CEMU_TARGETS OR _target STREQUAL "CemuBridge")
		set_target_properties(${_target} PROPERTIES FOLDER "Cemu")
	else()
		set_target_properties(${_target} PROPERTIES FOLDER "Dependencies")
	endif()
	list(APPEND _product_names "lib${_name}${CEMU_IOS_SUFFIX}.a")
endforeach()
list(SORT _product_names)
list(JOIN _product_names " " _product_names)
message(STATUS "Static libraries: ${_product_names}")
message(STATUS "Product to embed: CemuCore.framework")
