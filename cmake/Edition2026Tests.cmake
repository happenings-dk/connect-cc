# Edition2026Tests.cmake | cmake/Edition2026Tests.cmake | rev 0.1.0
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(edition_cpp_output "${generated}")
if(CONNECTCPP_PROTOBUF_LITE)
  set(edition_cpp_output "lite:${generated}")
endif()
set(schemas test/v2026/service.proto test/v2026/types.proto)
set(edition_sources
  "${generated}/test/v2026/service.pb.cc"
  "${generated}/test/v2026/service.connect.cc"
  "${generated}/test/v2026/types.pb.cc")
add_custom_command(
  OUTPUT ${edition_sources}
         "${generated}/test/v2026/service.pb.h"
         "${generated}/test/v2026/service.connect.h"
         "${generated}/test/v2026/types.pb.h"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${generated}"
  COMMAND ${connectcpp_protoc} --proto_path=${CMAKE_CURRENT_SOURCE_DIR}/tests/proto2026
    --proto_path=${CONNECTCPP_SOURCE_DEPS_PREFIX}/include --cpp_out=${edition_cpp_output}
    --connect-cpp_out=${generated}
    --plugin=protoc-gen-connect-cpp=${connectcpp_plugin_for_build} ${schemas}
  DEPENDS ${connectcpp_protoc} "${connectcpp_plugin_for_build}"
    tests/proto2026/test/v2026/service.proto tests/proto2026/test/v2026/types.proto
  VERBATIM)
target_sources(connectcpp_test PRIVATE tests/edition_2026_test.cc ${edition_sources})
