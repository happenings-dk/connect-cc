# Refresh the ephemeral test credentials on configure so an old build tree
# cannot retain an expired certificate. Publish the pair after generation.
if(connectcpp_cross_source_build)
  cmake_path(GET CONNECTCPP_HOST_PROTOC PARENT_PATH host_tool_directory)
  find_program(CONNECTCPP_OPENSSL openssl HINTS "${host_tool_directory}"
    NO_CMAKE_FIND_ROOT_PATH REQUIRED)
else()
  find_program(CONNECTCPP_OPENSSL openssl HINTS "${OPENSSL_ROOT_DIR}/bin" REQUIRED)
endif()
set(CONNECTCPP_TEST_CERT "${CMAKE_CURRENT_BINARY_DIR}/test-cert.pem")
set(CONNECTCPP_TEST_KEY "${CMAKE_CURRENT_BINARY_DIR}/test-key.pem")
set(certificate_config)
set(certificate_error_args ERROR_QUIET)
set(certificate_error)
if(CONNECTCPP_USE_SOURCE_DEPS)
  # A source OpenSSL install does not need a system configuration for fixtures.
  set(certificate_config "${CMAKE_CURRENT_BINARY_DIR}/test-openssl.cnf")
  file(WRITE "${certificate_config}" "[req]\ndistinguished_name = dn\n[dn]\n")
  set(certificate_config -config "${certificate_config}")
  set(certificate_error_args ERROR_VARIABLE certificate_error)
endif()
execute_process(COMMAND "${CONNECTCPP_OPENSSL}" req ${certificate_config} -x509 -newkey rsa:2048
  -nodes -keyout "${CONNECTCPP_TEST_KEY}.new" -out "${CONNECTCPP_TEST_CERT}.new"
  -days 30 -subj /CN=localhost
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
  -addext "extendedKeyUsage=serverAuth,clientAuth"
  RESULT_VARIABLE certificate_result OUTPUT_QUIET ${certificate_error_args})
if(NOT certificate_result STREQUAL "0")
  file(REMOVE "${CONNECTCPP_TEST_KEY}.new" "${CONNECTCPP_TEST_CERT}.new")
  if(certificate_error)
    string(PREPEND certificate_error "\n")
  endif()
  message(FATAL_ERROR "Cannot create ephemeral TLS test certificate (${certificate_result})${certificate_error}")
endif()
file(RENAME "${CONNECTCPP_TEST_KEY}.new" "${CONNECTCPP_TEST_KEY}")
file(RENAME "${CONNECTCPP_TEST_CERT}.new" "${CONNECTCPP_TEST_CERT}")
set(test_certificate_file "${CONNECTCPP_TEST_CERT}")
set(test_certificate_key "${CONNECTCPP_TEST_KEY}")
if(connectcpp_cross_source_build)
  # Run cross-built tests from the directory with their certificate files.
  cmake_path(GET CONNECTCPP_TEST_CERT FILENAME test_certificate_file)
  cmake_path(GET CONNECTCPP_TEST_KEY FILENAME test_certificate_key)
endif()
target_compile_definitions(connectcpp_test PRIVATE
  CONNECTCPP_TEST_CERT="${test_certificate_file}"
  CONNECTCPP_TEST_KEY="${test_certificate_key}")
