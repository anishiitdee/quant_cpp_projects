cmake_minimum_required(VERSION 3.16)
project(market_data_handler CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2")
add_compile_options(-Wall -Wextra -Wshadow)

find_package(Threads REQUIRED)

add_executable(mdh_demo src/main.cpp)
target_include_directories(mdh_demo PRIVATE include)
target_link_libraries(mdh_demo PRIVATE Threads::Threads)

enable_testing()
file(GLOB TEST_SRC tests/test_*.cpp)
add_executable(run_tests ${TEST_SRC})
target_include_directories(run_tests PRIVATE include tests)
target_link_libraries(run_tests PRIVATE Threads::Threads)
add_test(NAME unit_tests COMMAND run_tests)
