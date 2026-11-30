cmake_minimum_required(VERSION 3.14)

include(GoogleTest)

function(myweb_add_gtest name)
  add_executable(${name} ${name}.cpp ${ARGN})
  target_link_libraries(${name} PRIVATE GTest::gtest_main Threads::Threads)
  target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src/http_utils)
  set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test)
  gtest_discover_tests(${name})
endfunction()

myweb_add_gtest(gzip_cache_test ${PROJECT_SOURCE_DIR}/src/http_utils/gzip.cpp)
target_link_libraries(gzip_cache_test PRIVATE ${ZLIB_LIBRARIES})
target_include_directories(gzip_cache_test PRIVATE ${ZLIB_INCLUDE_DIRS})

myweb_add_gtest(http_protocol_test ${PROJECT_SOURCE_DIR}/src/http_utils/http_protocol.cpp)
myweb_add_gtest(etag_cache_bound_test ${PROJECT_SOURCE_DIR}/src/http_utils/etag_cache.cpp)
