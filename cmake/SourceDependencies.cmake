# SourceDependencies.cmake | cmake/SourceDependencies.cmake | rev 0.1.0
include("${CMAKE_CURRENT_LIST_DIR}/SourceBuildPlatform.cmake")
if(NOT IS_DIRECTORY "${CONNECTCPP_SOURCE_DEPS_PREFIX}/include")
  message(FATAL_ERROR
    "CONNECTCPP_SOURCE_DEPS_PREFIX must be an installed source dependency prefix")
endif()
set(CONNECTCPP_USE_SOURCE_DEPS ON)
list(PREPEND CMAKE_PREFIX_PATH "${CONNECTCPP_SOURCE_DEPS_PREFIX}")
set(ZLIB_ROOT "${CONNECTCPP_SOURCE_DEPS_PREFIX}")
set(ZLIB_USE_STATIC_LIBS ON)
find_package(ZLIB 1.4 EXACT MODULE REQUIRED)
find_package(Protobuf 37.0.0 EXACT CONFIG REQUIRED
  PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}" NO_DEFAULT_PATH)
find_package(absl 20260817 EXACT CONFIG REQUIRED
  PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}" NO_DEFAULT_PATH)
find_package(llhttp 9.5.0 EXACT CONFIG REQUIRED
  PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}" NO_DEFAULT_PATH)
find_package(nghttp2 1.71.0 EXACT CONFIG REQUIRED
  PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}" NO_DEFAULT_PATH)
set(OPENSSL_ROOT_DIR "${CONNECTCPP_SOURCE_DEPS_PREFIX}")
set(OPENSSL_USE_STATIC_LIBS ON)
find_package(OpenSSL 3.5.10 EXACT MODULE REQUIRED)
find_path(ASIO_INCLUDE_DIR asio/awaitable.hpp REQUIRED
  PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}/include" NO_DEFAULT_PATH)
set(connectcpp_nghttp2 nghttp2::nghttp2_static)

if(CMAKE_CROSSCOMPILING)
  if(NOT EXISTS "${CONNECTCPP_HOST_PROTOC}")
    message(FATAL_ERROR "Set CONNECTCPP_HOST_PROTOC to a runnable host Protobuf 37.0 compiler")
  endif()
  execute_process(COMMAND "${CONNECTCPP_HOST_PROTOC}" --version
    RESULT_VARIABLE protoc_result OUTPUT_VARIABLE protoc_version
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT protoc_result STREQUAL "0" OR NOT protoc_version MATCHES "^libprotoc 37\\.0(\\.0)?$")
    message(FATAL_ERROR "CONNECTCPP_HOST_PROTOC must run on the build host and report version 37.0")
  endif()
  set(connectcpp_cross_source_build ON)
  set(connectcpp_protoc "${CONNECTCPP_HOST_PROTOC}")
endif()
