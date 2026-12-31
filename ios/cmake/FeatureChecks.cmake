# Answers to the feature checks of the dependencies for iOS 16.5+ on arm64.
#
# Those checks try to link small programs. That cannot work reliably here (linking an iOS executable needs a bundle and a
# signature) and would start xcodebuild over a hundred times, so the results are filled in up front.

function(cemu_feature value)
	foreach(_name ${ARGN})
		set(${_name} "${value}" CACHE INTERNAL "Known for iOS")
	endforeach()
endfunction()

# --- LibreSSL
cemu_feature(1
	HAVE_ASPRINTF HAVE_FTRUNCATE HAVE_GETDELIM HAVE_GETLINE HAVE_GETOPT HAVE_STRCASECMP HAVE_STRLCAT HAVE_STRLCPY
	HAVE_STRNDUP HAVE_STRNLEN HAVE_STRSEP HAVE_STRTONUM HAVE_ARC4RANDOM_BUF HAVE_ARC4RANDOM_UNIFORM HAVE_GETPAGESIZE
	HAVE_GETPROGNAME HAVE_SYSLOG HAVE_VSYSLOG HAVE_MEMMEM HAVE_MACHINE_ENDIAN_H HAVE_ERR_H HAVE_NETINET_IP_H
	HAVE_ARPA_NAMESER_H HAVE_CLOCK_GETTIME HAVE_CFLAG_FNO_STRICT_OVERFLOW HAVE_CFLAG_FORTIFY_SOURCE
	HAVE_CFLAG_STACK_PROTECTOR_STRONG HAVE_MACOS_GETENTROPY)
cemu_feature(0
	HAVE_REALLOCARRAY HAVE_EXPLICIT_BZERO HAVE_GETAUXVAL HAVE_GETENTROPY HAVE_PLEDGE HAVE_UNVEIL HAVE_SYSLOG_R
	HAVE_TIMESPECSUB HAVE_TIMINGSAFE_BCMP HAVE_TIMINGSAFE_MEMCMP HAVE_ENDIAN_H HAVE_RESOLV_H HAVE_LDFLAG_Z_RELRO
	HAVE_LDFLAG_Z_NOW)

# --- curl ships its own table for Apple platforms
set(_CURL_PREFILL ON CACHE INTERNAL "")

# except for what depends on the TLS library
cemu_feature(1 HAVE_LIBRESSL HAVE_DES_ECB_ENCRYPT)
cemu_feature(0 HAVE_SSL_SET0_WBIO HAVE_AWSLC HAVE_BORINGSSL)

# --- the rest
cemu_feature(1 HAS_NULLPTR_WARNING BOOST_NOWIDE_HAS_LFS BOOST_NOWIDE_HAS_INIT_PRIORITY CMAKE_HAVE_LIBC_PTHREAD)
cemu_feature(1 HAVE_CLOCK_GETTIME_MONOTONIC HAVE_CLOCK_GETTIME_MONOTONIC_RAW HAVE_BUILTIN_AVAILABLE)

# --- type sizes, in the form check_type_size() leaves behind
function(cemu_type_size size)
	foreach(_name ${ARGN})
		cemu_feature(1 HAVE_SIZEOF_${_name})
		cemu_feature(${size} SIZEOF_${_name})
		cemu_feature("#define SIZEOF_${_name} ${size}" SIZEOF_${_name}_CODE)
	endforeach()
endfunction()
cemu_type_size(8 SIZE_T SSIZE_T LONG TIME_T OFF_T CURL_OFF_T)
cemu_type_size(4 INT SUSECONDS_T CURL_SOCKET_T)
cemu_type_size(1 SA_FAMILY_T)
cemu_feature(0 HAVE_SIZEOF___INT64)
cemu_feature(1 HAVE_SYS_TYPES_H HAVE_STDINT_H HAVE_STDDEF_H)
