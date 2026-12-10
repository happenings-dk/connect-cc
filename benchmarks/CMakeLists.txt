set(benchmark_schema_dir "${CMAKE_CURRENT_SOURCE_DIR}")
set(benchmark_generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(benchmark_messages echo.proto)
set(benchmark_message_sources "${benchmark_generated}/echo.pb.cc")
set(benchmark_message_headers "${benchmark_generated}/echo.pb.h")
if(CONNECTCPP_USE_SOURCE_DEPS)
  find_package(gRPC 1.86.0 EXACT CONFIG REQUIRED
    PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}" NO_DEFAULT_PATH)
  if(connectcpp_cross_source_build)
    if(NOT EXISTS "${CONNECTCPP_HOST_GRPC_EDITION_PLUGIN}")
      message(FATAL_ERROR "Set CONNECTCPP_HOST_GRPC_EDITION_PLUGIN to the runnable host protoc-gen-connectcpp-grpc")
    endif()
    set(benchmark_grpc_plugin "${CONNECTCPP_HOST_GRPC_EDITION_PLUGIN}")
  else()
    find_program(benchmark_grpc_plugin NAMES protoc-gen-connectcpp-grpc REQUIRED NO_CACHE
      PATHS "${CONNECTCPP_SOURCE_DEPS_PREFIX}/bin" NO_DEFAULT_PATH)
  endif()
  set(benchmark_grpc_plugin_command "${benchmark_grpc_plugin}")
  set(benchmark_schema_dir "${CMAKE_CURRENT_SOURCE_DIR}/edition2026")
  list(APPEND benchmark_messages payload.proto)
  list(APPEND benchmark_message_sources "${benchmark_generated}/payload.pb.cc")
  list(APPEND benchmark_message_headers "${benchmark_generated}/payload.pb.h")
else()
  find_package(gRPC CONFIG REQUIRED)
  set(benchmark_grpc_plugin gRPC::grpc_cpp_plugin)
  set(benchmark_grpc_plugin_command "$<TARGET_FILE:gRPC::grpc_cpp_plugin>")
endif()
get_target_property(protobuf_includes protobuf::libprotobuf INTERFACE_INCLUDE_DIRECTORIES)
set(benchmark_proto_paths "--proto_path=${benchmark_schema_dir}")
foreach(path IN LISTS protobuf_includes)
  if(EXISTS "${path}/google/protobuf/wrappers.proto")
    list(APPEND benchmark_proto_paths "--proto_path=${path}")
  endif()
endforeach()
set(benchmark_schema_dependencies ${benchmark_messages})
list(TRANSFORM benchmark_schema_dependencies PREPEND "${benchmark_schema_dir}/")
add_custom_command(
  OUTPUT ${benchmark_message_sources} ${benchmark_message_headers}
         "${benchmark_generated}/echo.grpc.pb.cc" "${benchmark_generated}/echo.grpc.pb.h"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${benchmark_generated}"
  COMMAND ${connectcpp_protoc} ${benchmark_proto_paths}
    --cpp_out=${benchmark_generated} ${benchmark_messages}
  COMMAND ${connectcpp_protoc} ${benchmark_proto_paths}
    --grpc_out=${benchmark_generated}
    --plugin=protoc-gen-grpc=${benchmark_grpc_plugin_command} echo.proto
  DEPENDS ${benchmark_schema_dependencies} ${connectcpp_protoc} ${benchmark_grpc_plugin}
  VERBATIM)
add_executable(connectcpp_benchmark main.cc
  ${benchmark_message_sources} "${benchmark_generated}/echo.grpc.pb.cc")
target_include_directories(connectcpp_benchmark PRIVATE "${benchmark_generated}")
target_link_libraries(connectcpp_benchmark PRIVATE connectcpp::connectcpp gRPC::grpc++)
if(CONNECTCPP_USE_SOURCE_DEPS)
  target_compile_definitions(connectcpp_benchmark PRIVATE CONNECTCPP_BENCHMARK_EDITION_2026=1)
endif()
if(NOT MSVC)
  target_compile_options(connectcpp_benchmark PRIVATE -Wall -Wextra -Wpedantic)
endif()
