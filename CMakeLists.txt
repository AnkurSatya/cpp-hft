cmake_minimum_required(VERSION 3.28)
project(cpp-hft CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_LIBPFM ON CACHE BOOL "Enable perf counters via libpfm" FORCE)

FetchContent_Declare(
  benchmark
  GIT_REPOSITORY https://github.com/google/benchmark.git
  GIT_TAG v1.9.1
)
FetchContent_MakeAvailable(benchmark)

# add_executable(cpp-hft benchmarks/bench.cpp)
add_executable(cpp-hft benchmarks/bench_object_pool.cpp)
target_include_directories(cpp-hft PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(cpp-hft PRIVATE benchmark::benchmark)
