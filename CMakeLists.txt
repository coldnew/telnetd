cmake_minimum_required(VERSION 3.10)
project(telnted C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# telnted requires util library for forkpty() on some systems
find_library(UTIL_LIB util)

add_executable(telnted telnted.c)

if(UTIL_LIB)
  target_link_libraries(telnted PRIVATE ${UTIL_LIB})
endif()

target_compile_options(telnted PRIVATE -Wall -Wextra -Wpedantic)
