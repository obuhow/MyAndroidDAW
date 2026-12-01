cmake_minimum_required(VERSION 3.22.1)

project(daw_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CORE_DSP_BUILD_TESTS OFF CACHE BOOL "Disable core-dsp tests in Android builds" FORCE)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../../../core-dsp
             ${CMAKE_CURRENT_BINARY_DIR}/core-dsp)

find_package(oboe REQUIRED CONFIG)

add_library(daw_engine SHARED AudioEngine.cpp JniBridge.cpp)
target_include_directories(daw_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(daw_engine PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(daw_engine PRIVATE android_daw::core_dsp oboe::oboe log)
