cmake_minimum_required(VERSION 3.14)

include(GoogleTest)

function(myweb_add_gtest name)
  add_executable(${name} ${name}.cpp ${ARGN})
  target_link_libraries(${name} PRIVATE GTest::gtest_main Threads::Threads)
  target_include_directories(${name} PRIVATE
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/src/http_utils)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test)
  gtest_discover_tests(${name} PROPERTIES LABELS "unit")
endfunction()

myweb_add_gtest(gzip_cache_test ${PROJECT_SOURCE_DIR}/src/http_utils/gzip.cpp)
target_link_libraries(gzip_cache_test PRIVATE ${ZLIB_LIBRARIES})
target_include_directories(gzip_cache_test PRIVATE ${ZLIB_INCLUDE_DIRS})

myweb_add_gtest(http_protocol_test ${PROJECT_SOURCE_DIR}/src/http_utils/http_protocol.cpp)
myweb_add_gtest(etag_cache_bound_test ${PROJECT_SOURCE_DIR}/src/http_utils/etag_cache.cpp)

set(MESSAGE_SOURCES
  ${PROJECT_SOURCE_DIR}/src/http_messages/http_request.cpp
  ${PROJECT_SOURCE_DIR}/src/http_messages/http_response.cpp
  ${PROJECT_SOURCE_DIR}/src/http_messages/http_request_method.cpp
  ${PROJECT_SOURCE_DIR}/src/http_messages/http_response_code.cpp)

myweb_add_gtest(http_request_parser_test
  ${PROJECT_SOURCE_DIR}/src/http_utils/http_request_parser.cpp
  ${MESSAGE_SOURCES})

myweb_add_gtest(http_message_test ${MESSAGE_SOURCES})

myweb_add_gtest(http_response_parser_test
  ${PROJECT_SOURCE_DIR}/src/http_utils/http_response_parser.cpp
  ${PROJECT_SOURCE_DIR}/src/http_utils/http_protocol.cpp
  ${MESSAGE_SOURCES})

myweb_add_gtest(config_test ${PROJECT_SOURCE_DIR}/src/config/config.cpp)
target_link_libraries(config_test PRIVATE config++)

myweb_add_gtest(cgi_exec_args_test ${PROJECT_SOURCE_DIR}/src/handler/cgi_exec_args.cpp)

myweb_add_gtest(etag_cache_test ${PROJECT_SOURCE_DIR}/src/http_utils/etag_cache.cpp)

myweb_add_gtest(log_format_test ${PROJECT_SOURCE_DIR}/src/logs/log_format.cpp)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(
  NAME integration.cgi_http_events
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration_test.py
)
set_tests_properties(integration.cgi_http_events PROPERTIES TIMEOUT 120 LABELS "integration")
