cmake_minimum_required(VERSION 3.16)
project(orbitrace C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -O2)

add_library(orbitrace STATIC lib/liborbitrace/orbitrace.c)
target_include_directories(orbitrace PUBLIC lib/liborbitrace)

add_subdirectory(probe)
add_subdirectory(demo/fsw)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/daemon/CMakeLists.txt)
  add_subdirectory(daemon)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/CMakeLists.txt)
  add_subdirectory(tools)
endif()
