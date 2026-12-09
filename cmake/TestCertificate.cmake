# Refresh the ephemeral test credentials on configure so an old build tree
# cannot retain an expired certificate. Publish the pair after generation.
find_program(CONNECTCPP_OPENSSL openssl HINTS "${OPENSSL_ROOT_DIR}/bin" REQUIRED)
set(CONNECTCPP_TEST_CERT "${CMAKE_CURRENT_BINARY_DIR}/test-cert.pem")
set(CONNECTCPP_TEST_KEY "${CMAKE_CURRENT_BINARY_DIR}/test-key.pem")
execute_process(COMMAND "${CONNECTCPP_OPENSSL}" req -x509 -newkey rsa:2048
  -nodes -keyout "${CONNECTCPP_TEST_KEY}.new" -out "${CONNECTCPP_TEST_CERT}.new"
  -days 30 -subj /CN=localhost
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
  -addext "extendedKeyUsage=serverAuth,clientAuth"
  RESULT_VARIABLE certificate_result OUTPUT_QUIET ERROR_QUIET)
if(NOT certificate_result STREQUAL "0")
  file(REMOVE "${CONNECTCPP_TEST_KEY}.new" "${CONNECTCPP_TEST_CERT}.new")
  message(FATAL_ERROR "Cannot create ephemeral TLS test certificate (${certificate_result})")
endif()
file(RENAME "${CONNECTCPP_TEST_KEY}.new" "${CONNECTCPP_TEST_KEY}")
file(RENAME "${CONNECTCPP_TEST_CERT}.new" "${CONNECTCPP_TEST_CERT}")
target_compile_definitions(connectcpp_test PRIVATE
  CONNECTCPP_TEST_CERT="${CONNECTCPP_TEST_CERT}"
  CONNECTCPP_TEST_KEY="${CONNECTCPP_TEST_KEY}")
