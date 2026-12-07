cmake_minimum_required(VERSION 3.22.1)

project(daw_engine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CORE_DSP_BUILD_TESTS OFF CACHE BOOL "Disable core-dsp tests in Android builds" FORCE)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../../../core-dsp
             ${CMAKE_CURRENT_BINARY_DIR}/core-dsp)

# Spec 004: the studio transport needs the sample-accurate metronome and the tempo grid.
# Both live in core-dsp (src/Metronome.cpp and src/TempoGrid.cpp) and are compiled into
# the android_daw::core_dsp target that is linked into daw_engine below. The check makes
# the dependency explicit so a broken core-dsp configuration fails at configure time.
# Spec 007: the mixdown/export path also depends on the channel EQ and the master
# limiter (src/BiquadFilter.cpp, src/ChannelEq.cpp, src/MasterLimiter.cpp).
get_target_property(core_dsp_sources core_dsp SOURCES)
foreach(required_source Metronome.cpp TempoGrid.cpp BiquadFilter.cpp ChannelEq.cpp MasterLimiter.cpp StereoReverb.cpp FftAnalyzer.cpp DynamicBiquadEQ.cpp SidechainUnmasker.cpp SmartReverb.cpp SignalPath.cpp PitchTracker.cpp VoiceAnalyzer.cpp Resampler.cpp WavImporter.cpp)
    if(NOT "${core_dsp_sources}" MATCHES "${required_source}")
        message(FATAL_ERROR
                "core-dsp must compile ${required_source}: the Spec 004 transport, "
                "Spec 007 mixdown FX and Spec 009 send reverb integrations depend on it.")
    endif()
endforeach()
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../../../core-dsp/include/dsp/ReductionPublication.h")
    message(FATAL_ERROR "core-dsp must provide dsp/ReductionPublication.h for lock-free telemetry publication")
endif()

find_package(oboe REQUIRED CONFIG)

add_library(daw_engine SHARED AudioEngine.cpp JniBridge.cpp)
target_include_directories(daw_engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(daw_engine PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(daw_engine PRIVATE android_daw::core_dsp oboe::oboe log)
