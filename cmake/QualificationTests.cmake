# QualificationTests.cmake | cmake/QualificationTests.cmake | rev 0.1.0
include(GoogleTest)
target_sources(connectcpp_test PRIVATE tests/api_qualification_test.cc)
if(connectcpp_cross_source_build AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
  return()
endif()

set(qualification_tests
  "ApiQualification.*" "*/ByteStreamContract.*" "UnaryByteStream.*"
  "GrpcProtocol.*" "GrpcWebProtocol.*" "Rpc.Grpc*ApplicationMetadata*"
  "Rpc.RoutesStreamingWithOneHeaderReadAndSaturatesCompletionDeadline"
  "StreamingPair.MetadataAndRetainedStreamLimitsAreEnforced")
list(JOIN qualification_tests ":" qualification_filter)
set(discovery_options)
if(NOT CONNECTCPP_PROTOBUF_LITE)
  list(APPEND discovery_options NO_PRETTY_VALUES)
endif()
if(connectcpp_cross_source_build)
  list(APPEND discovery_options DISCOVERY_MODE PRE_TEST)
endif()

# Use complementary filters so an unfiltered CTest run still runs each case once.
gtest_discover_tests(connectcpp_test ${discovery_options}
  TEST_FILTER "${qualification_filter}" TEST_LIST connectcpp_qualification_tests
  PROPERTIES TIMEOUT 15 LABELS qualification)
gtest_discover_tests(connectcpp_test ${discovery_options}
  TEST_FILTER "*-${qualification_filter}" PROPERTIES TIMEOUT 15)
