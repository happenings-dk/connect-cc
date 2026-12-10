find_program(CONNECTCPP_GO go REQUIRED)
file(GLOB connectcpp_codegen_sources CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/cmd/protoc-gen-connect-cpp/*.go"
  "${CMAKE_CURRENT_SOURCE_DIR}/internal/codegen/*.go")
set(CONNECTCPP_PLUGIN "${CMAKE_CURRENT_BINARY_DIR}/bin/protoc-gen-connect-cpp${CMAKE_EXECUTABLE_SUFFIX}")
set(connectcpp_go_build "${CONNECTCPP_GO}")
set(connectcpp_go_module_args)
if(CONNECTCPP_USE_SOURCE_DEPS OR (IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/vendor"
    AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor/modules.txt"))
  # The vendor directory contains C and C++ dependencies, tracked separately from Go.
  set(connectcpp_go_module_args -mod=readonly)
endif()
set(connectcpp_interop_race -race)
set(connectcpp_plugin_for_build "${CONNECTCPP_PLUGIN}")
if(connectcpp_cross_source_build)
  set(connectcpp_go_build "${CMAKE_COMMAND}" -E env
    GOOS=windows GOARCH=amd64 CGO_ENABLED=0 "${CONNECTCPP_GO}")
  set(connectcpp_interop_race)
  set(connectcpp_plugin_for_build "${CMAKE_CURRENT_BINARY_DIR}/host-bin/protoc-gen-connect-cpp")
  add_custom_command(OUTPUT "${connectcpp_plugin_for_build}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/host-bin"
    COMMAND ${CMAKE_COMMAND} -E env --unset=GOOS --unset=GOARCH CGO_ENABLED=0
      "${CONNECTCPP_GO}" build ${connectcpp_go_module_args} -buildvcs=false -trimpath
      -o "${connectcpp_plugin_for_build}" ./cmd/protoc-gen-connect-cpp
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS "${CONNECTCPP_GO}" ${connectcpp_codegen_sources} go.mod go.sum
    VERBATIM)
endif()
# Tool builds also run from source archives and Git worktrees. Use module
# metadata without requiring Go to discover the surrounding checkout.
add_custom_command(OUTPUT "${CONNECTCPP_PLUGIN}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bin"
  COMMAND ${connectcpp_go_build} build ${connectcpp_go_module_args} -buildvcs=false -trimpath
    -o "${CONNECTCPP_PLUGIN}" ./cmd/protoc-gen-connect-cpp
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  DEPENDS "${CONNECTCPP_GO}" ${connectcpp_codegen_sources} go.mod go.sum
  VERBATIM)
add_custom_target(connectcpp_codegen ALL DEPENDS "${CONNECTCPP_PLUGIN}")
install(PROGRAMS "${CONNECTCPP_PLUGIN}" DESTINATION ${CMAKE_INSTALL_BINDIR})
set(CONNECTCPP_CLI "${CMAKE_CURRENT_BINARY_DIR}/bin/connectcpp${CMAKE_EXECUTABLE_SUFFIX}")
file(GLOB_RECURSE connectcpp_tool_sources CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/internal/tool/*" "${CMAKE_CURRENT_SOURCE_DIR}/cmd/connectcpp/*")
add_custom_command(OUTPUT "${CONNECTCPP_CLI}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bin"
  COMMAND ${connectcpp_go_build} build ${connectcpp_go_module_args} -buildvcs=false -trimpath
    -o "${CONNECTCPP_CLI}" ./cmd/connectcpp
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  DEPENDS "${CONNECTCPP_GO}" ${connectcpp_tool_sources} go.mod go.sum
  VERBATIM)
add_custom_target(connectcpp_cli ALL DEPENDS "${CONNECTCPP_CLI}")
install(PROGRAMS "${CONNECTCPP_CLI}" DESTINATION ${CMAKE_INSTALL_BINDIR})
if(BUILD_TESTING AND NOT CONNECTCPP_PROTOBUF_LITE)
  set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
  add_custom_command(
    OUTPUT "${generated}/test/v1/echo.connect.cc" "${generated}/test/v1/echo.connect.h"
           "${generated}/test/v1/echo.pb.cc" "${generated}/test/v1/echo.pb.h"
           "${generated}/shared/v1/types.pb.cc" "${generated}/shared/v1/types.pb.h"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${generated}"
    COMMAND ${connectcpp_protoc} --proto_path=${CMAKE_CURRENT_SOURCE_DIR}/tests/proto
      --cpp_out=${generated} --connect-cpp_out=${generated}
      --plugin=protoc-gen-connect-cpp=${connectcpp_plugin_for_build}
      test/v1/echo.proto shared/v1/types.proto
    DEPENDS ${connectcpp_protoc} "${connectcpp_plugin_for_build}"
      tests/proto/test/v1/echo.proto tests/proto/shared/v1/types.proto
    VERBATIM)
  target_sources(connectcpp_test PRIVATE tests/generated_test.cc
    "${generated}/test/v1/echo.connect.cc" "${generated}/test/v1/echo.pb.cc"
    "${generated}/shared/v1/types.pb.cc")
  target_include_directories(connectcpp_test PRIVATE "${generated}")
  add_test(NAME Go.Generator COMMAND "${CONNECTCPP_GO}" test ${connectcpp_go_module_args} ./...)
  set_tests_properties(Go.Generator PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 120)
endif()
if(BUILD_TESTING AND NOT CONNECTCPP_PROTOBUF_LITE)
  add_custom_command(
    OUTPUT "${generated}/interop/v1/service.connect.cc" "${generated}/interop/v1/service.connect.h"
           "${generated}/interop/v1/service.pb.cc" "${generated}/interop/v1/service.pb.h"
    COMMAND ${connectcpp_protoc} --proto_path=${CMAKE_CURRENT_SOURCE_DIR}/tests/proto
      --cpp_out=${generated} --connect-cpp_out=${generated}
      --plugin=protoc-gen-connect-cpp=${connectcpp_plugin_for_build} interop/v1/service.proto
    DEPENDS ${connectcpp_protoc} "${connectcpp_plugin_for_build}" tests/proto/interop/v1/service.proto
    VERBATIM)
  add_executable(connectcpp_interop tests/interop_main.cc
    "${generated}/interop/v1/service.connect.cc" "${generated}/interop/v1/service.pb.cc")
  target_include_directories(connectcpp_interop PRIVATE "${generated}")
  target_link_libraries(connectcpp_interop PRIVATE connectcpp)
  # Compile the race-enabled Go helper during the build. A cold Go cache must
  # not consume the runtime timeout reserved for cross-language RPC checks.
  set(interop_go_test "${CMAKE_CURRENT_BINARY_DIR}/bin/connectcpp_interop_go_test${CMAKE_EXECUTABLE_SUFFIX}")
  add_custom_command(OUTPUT "${interop_go_test}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bin"
    COMMAND ${connectcpp_go_build} test ${connectcpp_go_module_args} -c ${connectcpp_interop_race}
      -o "${interop_go_test}" ./internal/interop
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS "${CONNECTCPP_GO}" internal/interop/interop_test.go go.mod go.sum
    VERBATIM)
  add_custom_target(connectcpp_interop_go_test ALL DEPENDS "${interop_go_test}")
  if(NOT connectcpp_cross_source_build)
    add_test(NAME Interop.Go COMMAND ${CMAKE_COMMAND} -E env
      CONNECTCPP_INTEROP_BINARY=$<TARGET_FILE:connectcpp_interop>
      "${interop_go_test}" -test.v)
    set_tests_properties(Interop.Go PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" TIMEOUT 90)
  endif()
endif()
if(BUILD_TESTING AND NOT CONNECTCPP_PROTOBUF_LITE)
  add_custom_command(
    OUTPUT "${generated}/test/v1/edition.connect.cc" "${generated}/test/v1/edition.connect.h"
           "${generated}/test/v1/edition.pb.cc" "${generated}/test/v1/edition.pb.h"
           "${generated}/shared/v1/edition.pb.cc" "${generated}/shared/v1/edition.pb.h"
    COMMAND ${connectcpp_protoc} --proto_path=${CMAKE_CURRENT_SOURCE_DIR}/tests/proto
      --cpp_out=${generated} --connect-cpp_out=${generated}
      --plugin=protoc-gen-connect-cpp=${connectcpp_plugin_for_build}
      test/v1/edition.proto shared/v1/edition.proto
    DEPENDS ${connectcpp_protoc} "${connectcpp_plugin_for_build}"
      tests/proto/test/v1/edition.proto tests/proto/shared/v1/edition.proto
    VERBATIM)
  target_sources(connectcpp_test PRIVATE tests/editions_test.cc
    "${generated}/test/v1/edition.connect.cc" "${generated}/test/v1/edition.pb.cc"
    "${generated}/shared/v1/edition.pb.cc")
endif()

if(BUILD_TESTING AND NOT CONNECTCPP_PROTOBUF_LITE AND CONNECTCPP_USE_SOURCE_DEPS)
  include(cmake/Edition2026Tests.cmake)
endif()
