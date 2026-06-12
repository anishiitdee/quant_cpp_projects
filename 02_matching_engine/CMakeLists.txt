cmake_minimum_required(VERSION 3.16)
project(matching_engine CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2")
add_compile_options(-Wall -Wextra -Wshadow)

add_executable(me_demo src/main.cpp)
target_include_directories(me_demo PRIVATE include)

enable_testing()
file(GLOB TEST_SRC tests/test_*.cpp)
add_executable(run_tests ${TEST_SRC})
target_include_directories(run_tests PRIVATE include tests)
add_test(NAME unit_tests COMMAND run_tests)
