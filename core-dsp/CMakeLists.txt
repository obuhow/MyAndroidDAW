cmake_minimum_required(VERSION 3.22)

project(android_daw_core_dsp VERSION 0.1.0 LANGUAGES CXX)

option(CORE_DSP_BUILD_TESTS "Build core-dsp unit tests" OFF)

add_library(core_dsp INTERFACE)
add_library(android_daw::core_dsp ALIAS core_dsp)

target_include_directories(core_dsp
    INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_compile_features(core_dsp INTERFACE cxx_std_20)

if(CORE_DSP_BUILD_TESTS)
    enable_testing()

    include(FetchContent)
    set(BUILD_GMOCK OFF CACHE BOOL "Disable GoogleMock for this project" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "Do not install GoogleTest" FORCE)

    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.15.2
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(googletest)

    add_executable(core_dsp_tests
        tests/RingBufferTest.cpp
    )
    target_link_libraries(core_dsp_tests
        PRIVATE
            android_daw::core_dsp
            GTest::gtest_main
    )
    target_compile_features(core_dsp_tests PRIVATE cxx_std_20)

    include(GoogleTest)
    gtest_discover_tests(core_dsp_tests)
endif()
