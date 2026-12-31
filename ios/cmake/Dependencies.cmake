# Third party libraries, built from source as static targets of the generated Xcode project.
# The archives are downloaded once by CMake when the project is generated.

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)
foreach(_policy CMP0077 CMP0135)
	set(CMAKE_POLICY_DEFAULT_${_policy} NEW)
endforeach()
# Several dependencies still declare compatibility with CMake < 3.5
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(CMAKE_SKIP_INSTALL_RULES ON)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/libpng")

# find_package(ZLIB / zstd / OpenSSL) inside dependencies resolves to our own targets
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/modules")

include("${CMAKE_CURRENT_LIST_DIR}/FeatureChecks.cmake")

# Deliberately not marked SYSTEM. Clang searches system paths last, so another copy of a library on the Mac (Homebrew, or
# headers in the host project's products folder) would win over the version that is built and linked here.
# cemu_dependency(name url sha256 [SOURCE_SUBDIR dir])
function(cemu_dependency name url sha256)
	FetchContent_Declare(${name} URL "${url}" URL_HASH SHA256=${sha256} EXCLUDE_FROM_ALL ${ARGN})
endfunction()

set(_gh https://github.com)
cemu_dependency(zlib ${_gh}/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
	9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23 SOURCE_SUBDIR none)
cemu_dependency(libpng ${_gh}/pnggroup/libpng/archive/refs/tags/v1.6.59.tar.gz
	2540302a1844ad2b2b501977abecfa850f265f97b78f065a712ab4074a89f5b5 SOURCE_SUBDIR none)
cemu_dependency(zstd ${_gh}/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
	eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3 SOURCE_SUBDIR none)
cemu_dependency(fmt ${_gh}/fmtlib/fmt/archive/refs/tags/12.1.0.tar.gz
	ea7de4299689e12b6dddd392f9896f08fb0777ac7168897a244a6d6085043fea)
cemu_dependency(glm ${_gh}/g-truc/glm/archive/refs/tags/1.0.2.tar.gz
	19edf2e860297efab1c74950e6076bf4dad9de483826bc95e2e0f2c758a43f65)
cemu_dependency(pugixml ${_gh}/zeux/pugixml/releases/download/v1.15/pugixml-1.15.tar.gz
	655ade57fa703fb421c2eb9a0113b5064bddb145d415dd1f88c79353d90d511a)
cemu_dependency(boost ${_gh}/boostorg/boost/releases/download/boost-1.89.0/boost-1.89.0-cmake.tar.xz
	67acec02d0d118b5de9eb441f5fb707b3a1cdd884be00ca24b9a73c995511f74)
cemu_dependency(libressl ${_gh}/libressl/portable/releases/download/v4.4.1/libressl-4.4.1.tar.gz
	290cdf1b53c086255dc302f118b98602a444e9ae6d11e9bfdd8c9b1b60aa3a22)
cemu_dependency(curl ${_gh}/curl/curl/releases/download/curl-8_24_0/curl-8.24.0.tar.xz
	fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174)

# Same commits as the git submodules of this Cemu version. SOURCE_SUBDIR points nowhere on purpose for the ones whose
# own CMake files are not used; they are only downloaded.
cemu_dependency(cubeb ${_gh}/mozilla/cubeb/archive/2071354a69aca7ed6df3b4222e305746c2113f60.tar.gz
	4d33e013518ece94a74bee8c5ead7c257cc2050a3dce4cd83192a81f39b2c892 SOURCE_SUBDIR none)
cemu_dependency(xbyak_aarch64 ${_gh}/fujitsu/xbyak_aarch64/archive/904b8923457f3ec0d6f82ea2d6832a792851194d.tar.gz
	bfda5e3d96c643451ec7b40e6da356b16b0d8862d6a9289fe38a1db6630927a2 SOURCE_SUBDIR none)
cemu_dependency(zarchive ${_gh}/Exzap/ZArchive/archive/d2c717730092c7bf8cbb033b12fd4001b7c4d932.tar.gz
	96a1be457dd289c24e33a76a1020d0a974d992f771dd3cb7a6dac9c8427e6f8e SOURCE_SUBDIR none)
cemu_dependency(imgui ${_gh}/ocornut/imgui/archive/f65bcf481ab34cd07d3909aab1479f409fa79f2f.tar.gz
	fc2f2f72e18a680b9ba141194ff5b35c940a11e58784d5d22aac7c8d7224592b SOURCE_SUBDIR none)
cemu_dependency(metal-cpp ${_gh}/bkaradzic/metal-cpp/archive/a63bd172ddcba73a3d87ca32032b66ad41ddb9a6.tar.gz
	68b77724c58d838451fa35aafc6c080eafe849c81dcb1b18fd8c3ca0a091df5e SOURCE_SUBDIR none)
cemu_dependency(rapidjson ${_gh}/Tencent/rapidjson/archive/297637bc0a0f00dc504dbc1a47ebdaa577f8ae19.tar.gz
	104f57d1512da80740a3eca7d7b2acee7f749d79dbf15328ad1869c5c962011b SOURCE_SUBDIR none)

# --- zlib and libpng, listed by hand to avoid their shared library and test targets
FetchContent_MakeAvailable(zlib libpng)
set(_zlib_files "")
foreach(_file adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast inflate inftrees trees uncompr zutil)
	list(APPEND _zlib_files "${zlib_SOURCE_DIR}/${_file}.c")
endforeach()
add_library(zlibstatic STATIC ${_zlib_files})
set_target_properties(zlibstatic PROPERTIES OUTPUT_NAME z)
target_compile_definitions(zlibstatic PUBLIC HAVE_UNISTD_H)
target_include_directories(zlibstatic PUBLIC "${zlib_SOURCE_DIR}")
add_library(ZLIB::ZLIB ALIAS zlibstatic)

set(_png_files "")
foreach(_file png pngerror pngget pngmem pngpread pngread pngrio pngrtran pngrutil pngset pngtrans pngwio pngwrite pngwtran pngwutil)
	list(APPEND _png_files "${libpng_SOURCE_DIR}/${_file}.c")
endforeach()
file(COPY_FILE "${libpng_SOURCE_DIR}/scripts/pnglibconf.h.prebuilt" "${CMAKE_CURRENT_BINARY_DIR}/libpng/pnglibconf.h" ONLY_IF_DIFFERENT)
add_library(png_static STATIC ${_png_files})
set_target_properties(png_static PROPERTIES OUTPUT_NAME png)
target_compile_definitions(png_static PRIVATE PNG_ARM_NEON_OPT=0)
target_include_directories(png_static PUBLIC "${libpng_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/libpng")
target_link_libraries(png_static PUBLIC ZLIB::ZLIB)

# --- zstd
FetchContent_MakeAvailable(zstd)
file(GLOB _zstd_files "${zstd_SOURCE_DIR}/lib/common/*.c" "${zstd_SOURCE_DIR}/lib/compress/*.c" "${zstd_SOURCE_DIR}/lib/decompress/*.c")
add_library(zstd_static STATIC ${_zstd_files})
set_target_properties(zstd_static PROPERTIES OUTPUT_NAME zstd)
target_compile_definitions(zstd_static PRIVATE ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0 ZSTD_MULTITHREAD)
target_include_directories(zstd_static PUBLIC "${zstd_SOURCE_DIR}/lib")
add_library(zstd::zstd ALIAS zstd_static)

# --- fmt, glm, pugixml
set(FMT_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(fmt glm pugixml)

# --- Boost: only what Cemu includes, plus whatever that depends on
set(BOOST_INCLUDE_LIBRARIES
	algorithm bind container dynamic_bitset headers iterator nowide predef program_options ptr_container random range
	signals2 static_string)
set(BOOST_ENABLE_CMAKE ON)
FetchContent_MakeAvailable(boost)
# Cemu links the catch-all Boost::headers target like it exists in an installed Boost
target_link_libraries(boost_headers INTERFACE
	Boost::algorithm Boost::bind Boost::container Boost::dynamic_bitset Boost::iterator Boost::predef
	Boost::ptr_container Boost::random Boost::range Boost::signals2 Boost::static_string)

# --- LibreSSL in place of OpenSSL, which has no CMake build
set(LIBRESSL_APPS OFF CACHE BOOL "" FORCE)
set(LIBRESSL_TESTS OFF CACHE BOOL "" FORCE)
set(LIBRESSL_SKIP_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(libressl)
add_library(OpenSSL::Crypto ALIAS crypto)
add_library(OpenSSL::SSL ALIAS ssl)

# --- curl, HTTP(S) only, certificates verified against the iOS trust store
set(HTTP_ONLY ON CACHE BOOL "" FORCE)
set(CURL_USE_OPENSSL ON CACHE BOOL "" FORCE)
set(USE_APPLE_SECTRUST ON CACHE BOOL "" FORCE)
set(CURL_ZLIB ON CACHE BOOL "" FORCE)
foreach(_off BUILD_CURL_EXE BUILD_SHARED_LIBS BUILD_LIBCURL_DOCS BUILD_MISC_DOCS ENABLE_CURL_MANUAL BUILD_EXAMPLES
		CURL_BROTLI CURL_ZSTD USE_NGHTTP2 USE_LIBIDN2 CURL_USE_LIBPSL CURL_USE_LIBSSH2 CURL_ENABLE_EXPORT_TARGET
		CURL_USE_PKGCONFIG CURL_USE_CMAKECONFIG PICKY_COMPILER)
	set(${_off} OFF CACHE BOOL "" FORCE)
endforeach()
set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
set(CURL_CA_BUNDLE none CACHE STRING "" FORCE)
set(CURL_CA_PATH none CACHE STRING "" FORCE)
FetchContent_MakeAvailable(curl)

# --- cubeb: public headers only, see audio/cubeb_ios.mm
FetchContent_MakeAvailable(cubeb)
add_library(cubeb STATIC audio/cubeb_ios.mm)
add_library(cubeb::cubeb ALIAS cubeb)
target_compile_options(cubeb PRIVATE -fobjc-arc)
target_compile_features(cubeb PUBLIC cxx_std_20)
target_include_directories(cubeb PUBLIC "${cubeb_SOURCE_DIR}/include" "${CMAKE_CURRENT_BINARY_DIR}/cubeb")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/cubeb/cubeb_export.h" "#pragma once\n#define CUBEB_EXPORT\n")

# --- the rest, small enough to list by hand
FetchContent_MakeAvailable(xbyak_aarch64 zarchive imgui metal-cpp rapidjson)

add_library(xbyak_aarch64 STATIC
	"${xbyak_aarch64_SOURCE_DIR}/src/xbyak_aarch64_impl.cpp"
	"${xbyak_aarch64_SOURCE_DIR}/src/util_impl.cpp")
target_include_directories(xbyak_aarch64 PUBLIC
	"${xbyak_aarch64_SOURCE_DIR}" "${xbyak_aarch64_SOURCE_DIR}/src" "${xbyak_aarch64_SOURCE_DIR}/xbyak_aarch64")
target_compile_features(xbyak_aarch64 PUBLIC cxx_std_11)
# must match what Cemu sees through CemuIOS.h
target_compile_options(xbyak_aarch64 PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/core/NoMapJIT.h")

add_library(zarchive STATIC
	"${zarchive_SOURCE_DIR}/src/zarchivewriter.cpp"
	"${zarchive_SOURCE_DIR}/src/zarchivereader.cpp"
	"${zarchive_SOURCE_DIR}/src/sha_256.c")
add_library(ZArchive::zarchive ALIAS zarchive)
target_include_directories(zarchive PUBLIC "${zarchive_SOURCE_DIR}/include")
target_compile_features(zarchive PUBLIC cxx_std_20)
target_link_libraries(zarchive PRIVATE zstd::zstd)

find_package(Threads REQUIRED)

# glslang is only used by the Vulkan renderer, but Cemu links it unconditionally
add_library(cemu_no_glslang INTERFACE)
add_library(glslang::glslang ALIAS cemu_no_glslang)
add_library(glslang::SPIRV ALIAS cemu_no_glslang)

# --- bundled H.264 decoder. Its assembly needs the C preprocessor and finds its macros through the include path.
add_subdirectory("${CEMU_ROOT}/dependencies/ih264d" ih264d EXCLUDE_FROM_ALL)
get_target_property(_ih264d_sources ih264d SOURCES)
list(FILTER _ih264d_sources INCLUDE REGEX "\\.s$")
list(TRANSFORM _ih264d_sources PREPEND "${CEMU_ROOT}/dependencies/ih264d/")
set_source_files_properties(${_ih264d_sources} TARGET_DIRECTORY ih264d PROPERTIES
	COMPILE_OPTIONS "-xassembler-with-cpp;-I${CEMU_ROOT}/dependencies/ih264d/common/armv8")
