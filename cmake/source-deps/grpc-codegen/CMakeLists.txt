# CMakeLists.txt | cmake/source-deps/grpc-codegen/CMakeLists.txt | rev 0.1.0
cmake_minimum_required(VERSION 3.25)
project(connectcpp_grpc_codegen LANGUAGES CXX)

set(ZLIB_ROOT "${CONNECTCPP_SOURCE_DEPS_PREFIX}")
set(ZLIB_USE_STATIC_LIBS ON)
find_package(ZLIB 1.4 EXACT MODULE REQUIRED)
set(OPENSSL_ROOT_DIR "${CONNECTCPP_SOURCE_DEPS_PREFIX}")
set(OPENSSL_USE_STATIC_LIBS ON)
find_package(OpenSSL 3.5.10 EXACT MODULE REQUIRED)
find_package(Protobuf 37.0.0 EXACT CONFIG REQUIRED
  PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}" NO_DEFAULT_PATH)
find_package(gRPC 1.86.0 EXACT CONFIG REQUIRED
  PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}" NO_DEFAULT_PATH)

add_executable(protoc-gen-connectcpp-grpc "${CONNECTCPP_GRPC_CODEGEN_SOURCE}")
target_compile_features(protoc-gen-connectcpp-grpc PRIVATE cxx_std_20)
set_target_properties(protoc-gen-connectcpp-grpc PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(protoc-gen-connectcpp-grpc SYSTEM PRIVATE "${CONNECTCPP_GRPC_SOURCE_DIR}")
target_link_libraries(protoc-gen-connectcpp-grpc PRIVATE gRPC::grpc_plugin_support protobuf::libprotoc)
install(TARGETS protoc-gen-connectcpp-grpc RUNTIME DESTINATION bin)
