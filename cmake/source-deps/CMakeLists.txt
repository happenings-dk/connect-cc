# CMakeLists.txt | cmake/source-deps/CMakeLists.txt | rev 0.1.0
cmake_minimum_required(VERSION 3.25)
project(connectcpp_source_dependencies LANGUAGES C CXX)
include(ExternalProject)
include("${CMAKE_CURRENT_LIST_DIR}/../SourceBuildPlatform.cmake")

set(CONNECTCPP_VENDOR_DIR "${CMAKE_CURRENT_LIST_DIR}/../../vendor" CACHE PATH
  "Extracted dependency source directory")
set(CONNECTCPP_SOURCE_DEPS_JOBS "2" CACHE STRING
  "Parallel jobs per dependency. Build the outer project with --parallel 1.")
set(CONNECTCPP_HOST_PROTOC "" CACHE FILEPATH
  "Runnable Protobuf 37.0 compiler for a cross build")
set(CONNECTCPP_HOST_GRPC_CPP_PLUGIN "" CACHE FILEPATH
  "Runnable gRPC 1.86.0 C++ plugin for a cross build")
set(CONNECTCPP_OPENSSL_CROSS_PREFIX "" CACHE STRING
  "Override the OpenSSL cross tool prefix inferred from a GCC executable")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(CONNECTCPP_OPENSSL_DIRECTORY "/etc/ssl" CACHE PATH
    "Linux OpenSSL configuration and trust directory")
endif()
if(NOT CONNECTCPP_SOURCE_DEPS_JOBS MATCHES "^[1-9][0-9]*$")
  message(FATAL_ERROR "CONNECTCPP_SOURCE_DEPS_JOBS must be a positive integer")
endif()
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set(CMAKE_INSTALL_PREFIX "${CMAKE_CURRENT_BINARY_DIR}/install" CACHE PATH
    "Source dependency installation prefix" FORCE)
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Dependency build configuration" FORCE)
endif()
cmake_path(ABSOLUTE_PATH CONNECTCPP_VENDOR_DIR NORMALIZE)
set(dependency_prefix "${CMAKE_INSTALL_PREFIX}")

# Each dependency configures against installed targets from its prerequisites.
set(dependency_args
  "-DCMAKE_INSTALL_PREFIX:PATH=<INSTALL_DIR>"
  "-DCMAKE_PREFIX_PATH:PATH=<INSTALL_DIR>"
  "-DCONNECTCPP_SOURCE_DEPS_PREFIX:PATH=<INSTALL_DIR>"
  "-DCMAKE_INSTALL_LIBDIR:PATH=lib"
  "-DCMAKE_BUILD_TYPE:STRING=${CMAKE_BUILD_TYPE}"
  "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}"
  "-DCMAKE_CXX_COMPILER:FILEPATH=${CMAKE_CXX_COMPILER}"
  "-DCMAKE_MAKE_PROGRAM:FILEPATH=${CMAKE_MAKE_PROGRAM}"
  "-DCMAKE_C_FLAGS:STRING=${CMAKE_C_FLAGS}"
  "-DCMAKE_CXX_FLAGS:STRING=${CMAKE_CXX_FLAGS}"
  "-DCMAKE_EXE_LINKER_FLAGS:STRING=${CMAKE_EXE_LINKER_FLAGS}"
  "-DCMAKE_CXX_STANDARD:STRING=20"
  "-DCMAKE_POSITION_INDEPENDENT_CODE:BOOL=ON"
  "-DBUILD_SHARED_LIBS:BOOL=OFF"
  "-DBUILD_TESTING:BOOL=OFF")
string(TOUPPER "${CMAKE_BUILD_TYPE}" dependency_configuration)
foreach(language C CXX)
  set(flags "CMAKE_${language}_FLAGS_${dependency_configuration}")
  list(APPEND dependency_args "-D${flags}:STRING=${${flags}}")
endforeach()
if(CMAKE_TOOLCHAIN_FILE)
  list(APPEND dependency_args "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}")
endif()
if(CONNECTCPP_UCRT64_BIN_DIR)
  list(APPEND dependency_args "-DCONNECTCPP_UCRT64_BIN_DIR:PATH=${CONNECTCPP_UCRT64_BIN_DIR}")
endif()
if(CMAKE_RC_COMPILER)
  list(APPEND dependency_args "-DCMAKE_RC_COMPILER:FILEPATH=${CMAKE_RC_COMPILER}")
endif()

function(require_source path marker)
  if(NOT EXISTS "${CONNECTCPP_VENDOR_DIR}/${path}/${marker}")
    message(FATAL_ERROR
      "Missing ${CONNECTCPP_VENDOR_DIR}/${path}/${marker}. Run scripts/fetch-dependencies.sh.")
  endif()
endfunction()

function(add_dependency name directory)
  cmake_parse_arguments(PARSE_ARGV 2 ARG "COPY_SOURCE" "SUBMODULE_SOURCE;SUBMODULE_DESTINATION" "DEPENDS;OPTIONS")
  require_source("${directory}" CMakeLists.txt)
  set(source "${CONNECTCPP_VENDOR_DIR}/${directory}")
  set(download_command "${CMAKE_COMMAND}" -E true)
  if(ARG_COPY_SOURCE)
    set(download_command "${CMAKE_COMMAND}" -E copy_directory "${source}" <SOURCE_DIR>)
    set(source "${CMAKE_CURRENT_BINARY_DIR}/${name}-source")
    if(ARG_SUBMODULE_SOURCE)
      list(APPEND download_command COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CONNECTCPP_VENDOR_DIR}/${ARG_SUBMODULE_SOURCE}" "<SOURCE_DIR>/${ARG_SUBMODULE_DESTINATION}")
    endif()
  endif()
  ExternalProject_Add(${name}
    SOURCE_DIR "${source}"
    INSTALL_DIR "${dependency_prefix}"
    DOWNLOAD_COMMAND ${download_command}
    UPDATE_COMMAND ""
    CMAKE_ARGS ${dependency_args} ${ARG_OPTIONS}
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR>
      --config "${CMAKE_BUILD_TYPE}" --parallel "${CONNECTCPP_SOURCE_DEPS_JOBS}"
    DEPENDS ${ARG_DEPENDS})
endfunction()

require_source(asio-asio-1-38-2 include/asio/awaitable.hpp)
ExternalProject_Add(asio
  SOURCE_DIR "${CONNECTCPP_VENDOR_DIR}/asio-asio-1-38-2"
  INSTALL_DIR "${dependency_prefix}"
  DOWNLOAD_COMMAND ""
  UPDATE_COMMAND ""
  CONFIGURE_COMMAND ""
  BUILD_COMMAND ""
  INSTALL_COMMAND "${CMAKE_COMMAND}" -E copy_directory
    <SOURCE_DIR>/include <INSTALL_DIR>/include)

add_dependency(zlib zlib-1.4 OPTIONS
  -DZLIB_BUILD_SHARED=OFF -DZLIB_BUILD_STATIC=ON -DZLIB_BUILD_TESTING=OFF)
set(abseil_options
  -DABSL_PROPAGATE_CXX_STD=ON -DABSL_ENABLE_INSTALL=ON -DABSL_BUILD_TESTING=OFF)
if(MINGW)
  list(APPEND abseil_options
    "-DCMAKE_PROJECT_absl_INCLUDE:FILEPATH=${CMAKE_CURRENT_LIST_DIR}/AbseilUcrt.cmake")
endif()
add_dependency(abseil abseil-cpp-20260817.0 OPTIONS ${abseil_options})
# llhttp writes its generated pkg-config file into its source tree.
add_dependency(llhttp llhttp-release-v9.5.0 COPY_SOURCE OPTIONS
  -DLLHTTP_BUILD_SHARED_LIBS=OFF -DLLHTTP_BUILD_STATIC_LIBS=ON)
add_dependency(nghttp2 nghttp2-1.71.0 OPTIONS
  -DBUILD_STATIC_LIBS=ON -DENABLE_LIB_ONLY=ON -DENABLE_DOC=OFF)
add_dependency(googletest googletest-1.18.0 OPTIONS
  -DBUILD_GMOCK=OFF -DINSTALL_GTEST=ON)

require_source(openssl-3.5.10 Configure)
find_program(CONNECTCPP_PERL perl REQUIRED)
find_program(CONNECTCPP_MAKE NAMES gmake make REQUIRED)
set(openssl_args no-shared no-tests --libdir=lib)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  list(APPEND openssl_args "--openssldir=${CONNECTCPP_OPENSSL_DIRECTORY}")
endif()
set(openssl_environment "CC=${CMAKE_C_COMPILER}")
set(openssl_prefix "${dependency_prefix}")
if(MINGW)
  list(PREPEND openssl_args mingw64)
  if(CMAKE_CROSSCOMPILING)
    set(openssl_cross_prefix "${CONNECTCPP_OPENSSL_CROSS_PREFIX}")
    if(NOT openssl_cross_prefix)
      string(REGEX REPLACE "gcc(\\.exe)?$" "" openssl_cross_prefix "${CMAKE_C_COMPILER}")
      if(openssl_cross_prefix STREQUAL CMAKE_C_COMPILER)
        message(FATAL_ERROR "Set CONNECTCPP_OPENSSL_CROSS_PREFIX for this cross compiler")
      endif()
    endif()
    list(APPEND openssl_args "--cross-compile-prefix=${openssl_cross_prefix}")
    set(openssl_environment "CC=gcc")
  elseif(CMAKE_HOST_WIN32)
    # OpenSSL's Unix makefile uses paths accepted by the MSYS Perl and make.
    find_program(CONNECTCPP_CYGPATH cygpath REQUIRED)
    execute_process(COMMAND "${CONNECTCPP_CYGPATH}" -u "${dependency_prefix}"
      OUTPUT_VARIABLE openssl_prefix OUTPUT_STRIP_TRAILING_WHITESPACE
      COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${CONNECTCPP_CYGPATH}" -u "${CMAKE_C_COMPILER}"
      OUTPUT_VARIABLE openssl_compiler OUTPUT_STRIP_TRAILING_WHITESPACE
      COMMAND_ERROR_IS_FATAL ANY)
    set(openssl_environment "CC=${openssl_compiler}")
    execute_process(COMMAND "${CONNECTCPP_CYGPATH}" -u
      "${CONNECTCPP_VENDOR_DIR}/openssl-3.5.10/Configure"
      OUTPUT_VARIABLE openssl_configure OUTPUT_STRIP_TRAILING_WHITESPACE
      COMMAND_ERROR_IS_FATAL ANY)
  endif()
endif()
if(NOT openssl_configure)
  set(openssl_configure "<SOURCE_DIR>/Configure")
endif()
ExternalProject_Add(openssl
  SOURCE_DIR "${CONNECTCPP_VENDOR_DIR}/openssl-3.5.10"
  INSTALL_DIR "${dependency_prefix}"
  DOWNLOAD_COMMAND ""
  UPDATE_COMMAND ""
  CONFIGURE_COMMAND "${CMAKE_COMMAND}" -E env ${openssl_environment}
    "${CONNECTCPP_PERL}" "${openssl_configure}" "--prefix=${openssl_prefix}" ${openssl_args}
  BUILD_COMMAND "${CONNECTCPP_MAKE}" "-j${CONNECTCPP_SOURCE_DEPS_JOBS}"
  INSTALL_COMMAND "${CONNECTCPP_MAKE}" install_sw)

add_dependency(protobuf protobuf-37.0 DEPENDS abseil zlib OPTIONS
  -Dprotobuf_BUILD_TESTS=OFF
  -Dprotobuf_LOCAL_DEPENDENCIES_ONLY=ON -Dprotobuf_WITH_ZLIB=ON
  "-DZLIB_ROOT:PATH=<INSTALL_DIR>" -DZLIB_USE_STATIC_LIBS=ON)
# GitHub's gRPC source archive omits these submodules.
add_dependency(cares c-ares-bc91829cce983a35ec01f5dbc05465858a3df469 OPTIONS
  -DCARES_SHARED=OFF -DCARES_STATIC=ON -DCARES_BUILD_TESTS=OFF -DCARES_BUILD_TOOLS=OFF)
add_dependency(re2 re2-0c5616df9c0aaa44c9440d87422012423d91c7d1 DEPENDS abseil OPTIONS
  -DRE2_BUILD_TESTING=OFF)

set(grpc_options
  -DgRPC_BUILD_TESTS=OFF -DgRPC_DOWNLOAD_ARCHIVES=OFF -DgRPC_INSTALL=ON -DgRPC_USE_SYSTEMD=OFF
  "-DCMAKE_PROJECT_grpc_INCLUDE:FILEPATH=${CMAKE_CURRENT_LIST_DIR}/GrpcSourceIncludes.cmake"
  -DgRPC_BUILD_GRPC_CSHARP_PLUGIN=OFF -DgRPC_BUILD_GRPC_NODE_PLUGIN=OFF
  -DgRPC_BUILD_GRPC_OBJECTIVE_C_PLUGIN=OFF -DgRPC_BUILD_GRPC_PHP_PLUGIN=OFF
  -DgRPC_BUILD_GRPC_PYTHON_PLUGIN=OFF -DgRPC_BUILD_GRPC_RUBY_PLUGIN=OFF
  "-DZLIB_ROOT:PATH=<INSTALL_DIR>" -DZLIB_USE_STATIC_LIBS=ON
  "-DOPENSSL_ROOT_DIR:PATH=<INSTALL_DIR>" -DOPENSSL_USE_STATIC_LIBS=ON)
foreach(provider ABSL CARES PROTOBUF RE2 SSL ZLIB)
  list(APPEND grpc_options "-DgRPC_${provider}_PROVIDER=package")
endforeach()
if(CMAKE_CROSSCOMPILING)
  if(NOT CONNECTCPP_HOST_PROTOC)
    message(FATAL_ERROR "Set CONNECTCPP_HOST_PROTOC to a runnable host Protobuf 37.0 compiler")
  endif()
  list(APPEND grpc_options "-D_gRPC_PROTOBUF_PROTOC_EXECUTABLE:FILEPATH=${CONNECTCPP_HOST_PROTOC}")
  if(CONNECTCPP_HOST_GRPC_CPP_PLUGIN)
    list(APPEND grpc_options "-D_gRPC_CPP_PLUGIN:FILEPATH=${CONNECTCPP_HOST_GRPC_CPP_PLUGIN}")
  endif()
endif()
# gRPC requires its checked-out protocol definitions even with upstream tests off.
set(grpc_proto grpc-proto-dd549fc4ed04b60b0fdd3866b82ef0a7c87c6e4f)
require_source("${grpc_proto}" grpc/health/v1/health.proto)
add_dependency(grpc grpc-1.86.0 COPY_SOURCE
  SUBMODULE_SOURCE "${grpc_proto}" SUBMODULE_DESTINATION third_party/grpc-proto
  DEPENDS abseil cares openssl protobuf re2 zlib OPTIONS ${grpc_options})

# Build the benchmark generator against gRPC's installed support archive and
# the pinned compiler headers, which gRPC does not install.
ExternalProject_Add(benchmark_grpc_codegen
  SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/grpc-codegen"
  INSTALL_DIR "${dependency_prefix}"
  DOWNLOAD_COMMAND ""
  UPDATE_COMMAND ""
  CMAKE_ARGS ${dependency_args}
    "-DCONNECTCPP_GRPC_SOURCE_DIR:PATH=${CMAKE_CURRENT_BINARY_DIR}/grpc-source"
    "-DCONNECTCPP_GRPC_CODEGEN_SOURCE:FILEPATH=${CMAKE_CURRENT_LIST_DIR}/../../benchmarks/grpc_codegen.cc"
  BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR>
    --config "${CMAKE_BUILD_TYPE}" --parallel "${CONNECTCPP_SOURCE_DEPS_JOBS}"
  BUILD_ALWAYS ON
  DEPENDS grpc)
