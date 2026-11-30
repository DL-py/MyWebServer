cmake_minimum_required (VERSION 3.14)

get_filename_component(CUR_DIR ${CMAKE_CURRENT_SOURCE_DIR} NAME)
SET(LIBRARY_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/devel/lib/${CUR_DIR})

set(CMAKE_BUILD_TYPE "Debug")
set(CMAKE_CXX_FLAGS_DEBUG "$ENV{CXXFLAGS} -ggdb")

add_library(http_hanlder SHARED handler.cpp handler_simple.cpp handler_cgi.cpp cgi_exec_args.cpp user_handler.cpp)
target_link_libraries(http_hanlder auth db)