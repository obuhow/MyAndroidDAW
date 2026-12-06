cmake_minimum_required(VERSION 3.22)

project(android_daw_core_dsp VERSION 0.1.0 LANGUAGES CXX)

option(CORE_DSP_BUILD_TESTS "Build core-dsp unit tests" OFF)

add_library(core_dsp STATIC
    src/WavFile.cpp
    src/Resampler.cpp
    src/WavImporter.cpp
    src/Mixer.cpp
    src/OfflineMixdown.cpp
    src/TempoGrid.cpp
    src/Metronome.cpp
    src/BiquadFilter.cpp
    src/ChannelEq.cpp
    src/MasterLimiter.cpp
    src/StereoReverb.cpp
    src/FftAnalyzer.cpp
    src/DynamicBiquadEQ.cpp
    src/OverdubEngine.cpp
    src/SidechainUnmasker.cpp
    src/SmartReverb.cpp
    src/SignalPath.cpp
    src/PitchTracker.cpp
    src/VoiceAnalyzer.cpp
)
add_library(android_daw::core_dsp ALIAS core_dsp)

target_include_directories(core_dsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(core_dsp PUBLIC cxx_std_20)

if(CORE_DSP_BUILD_TESTS)
    enable_testing()

    include(FetchContent)
    find_package(Threads REQUIRED)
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
        tests/InputRouterTest.cpp
        tests/WavFileTest.cpp
        tests/ResamplerTest.cpp
        tests/WavImporterTest.cpp
        tests/MixerTest.cpp
        tests/LiveExportParityTest.cpp
        tests/OfflineMixdownTest.cpp
        tests/TempoGridTest.cpp
        tests/MetronomeTest.cpp
        tests/ChannelEqTest.cpp
        tests/MasterLimiterTest.cpp
        tests/StereoReverbTest.cpp
        tests/FftAnalyzerTest.cpp
        tests/DynamicBiquadEQTest.cpp
        tests/OverdubEngineTest.cpp
        tests/SidechainUnmaskerTest.cpp
        tests/SignalPathTest.cpp
        tests/SmartReverbTest.cpp
        tests/PitchTrackerTest.cpp
        tests/VoiceAnalyzerTest.cpp
    )
    target_link_libraries(core_dsp_tests
        PRIVATE
            android_daw::core_dsp
            GTest::gtest_main
            Threads::Threads
    )
    target_compile_features(core_dsp_tests PRIVATE cxx_std_20)

    include(GoogleTest)
    gtest_discover_tests(core_dsp_tests)
endif()