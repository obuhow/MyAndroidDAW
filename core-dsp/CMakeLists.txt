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
    src/LatencyAlignment.cpp
    src/SidechainUnmasker.cpp
    src/SmartReverb.cpp
    src/StylePresetTransaction.cpp
    src/SignalPath.cpp
    src/m5/M5SignalPath.cpp
    src/PitchTracker.cpp
    src/VoiceAnalyzer.cpp
    src/m5/M5FeatureExtractor.cpp
    src/m5/ModulationTimeline.cpp
    src/m5/MicroTunerControl.cpp
    src/m5/VoiceMasterMicroTuner.cpp
    src/m5/PitchShiftKernel.cpp
    src/m5/PhaseVocoder.cpp
    src/m5/BandlimitedResampler.cpp
    src/m5/DelayCompensation.cpp
    src/m5/VoiceProfile.cpp
    src/m5/RegisterEstimator.cpp
    src/m5/VoiceProfileProjection.cpp
    src/m5/TimbralMirrorControl.cpp
    src/m5/TimbralMirror.cpp
    src/m5/HarmonicContextAnalyzer.cpp
    src/m5/HarmonicContextTimeline.cpp
    src/m5/SympatheticResonator.cpp
    src/m5/GhostHarmonySelector.cpp
    src/m5/GhostHarmony.cpp
    src/m5/BreathGroove.cpp
    src/m5/Tremolo.cpp
    src/m5/MicroDetune.cpp
    src/m5/Glue.cpp
    src/m5/PolyphaseOversampler.cpp
    src/m5/KeysRoleRouting.cpp
    src/m5/KeysWetRouting.cpp
    src/m5/KeysTailControl.cpp
    src/m5/KeysTailRenderer.cpp
    src/m5/RenderedWetTimeline.cpp
    src/m5/M5TimelineStore.cpp
    src/m5/M5CacheStore.cpp
    src/m5/M5PagePool.cpp
    src/m5/M5TimelineBuilder.cpp
    src/m5/M5Prefetch.cpp
    src/m5/M5ResidentReader.cpp
    src/m5/M5ControlProvider.cpp
    src/m5/M5RenderBundle.cpp
    src/m5/M5RenderWorker.cpp
    src/m5/M5RenderCoordinator.cpp
    src/m5/M5RenderPreparation.cpp
)
add_library(android_daw::core_dsp ALIAS core_dsp)

target_include_directories(core_dsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(core_dsp PUBLIC cxx_std_20)
set_target_properties(core_dsp PROPERTIES CXX_EXTENSIONS OFF)

if(CORE_DSP_BUILD_TESTS)
    enable_testing()
    target_compile_definitions(core_dsp PRIVATE CORE_DSP_TEST_WAV_READ_HOOK CORE_DSP_TEST_WAV_WRITE_HOOK)

    include(FetchContent)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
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
        tests/LatencyAlignmentTest.cpp
        tests/AudioEngineRecordingTest.cpp
        tests/SidechainUnmaskerTest.cpp
        tests/SignalPathBusTest.cpp
        tests/SignalPathTest.cpp
        tests/SmartReverbTest.cpp
        tests/StylePresetTransactionTest.cpp
        tests/PitchTrackerTest.cpp
        tests/VoiceAnalyzerTest.cpp
        tests/HandleRegistryTest.cpp
        tests/M5FeatureExtractorTest.cpp
        tests/ModulationTimelineTest.cpp
        tests/M5ControlRtSafetyTest.cpp
        tests/MicroTunerControlTest.cpp
        tests/VoiceMasterMicroTunerTest.cpp
        tests/DelayCompensationTest.cpp
        tests/M5MicroTunerRtSafetyTest.cpp
        tests/VoiceProfileTest.cpp
        tests/RegisterEstimatorTest.cpp
        tests/VoiceProfileProjectionTest.cpp
        tests/TimbralMirrorControlTest.cpp
        tests/TimbralMirrorTest.cpp
        tests/M5TimbralMirrorRtSafetyTest.cpp
        tests/HarmonicContextAnalyzerTest.cpp
        tests/HarmonicContextTimelineTest.cpp
        tests/SympatheticResonatorTest.cpp
        tests/GhostHarmonySelectorTest.cpp
        tests/GhostHarmonyTest.cpp
        tests/BreathGrooveTest.cpp
        tests/TremoloTest.cpp
        tests/MicroDetuneTest.cpp
        tests/GlueTest.cpp
        tests/PolyphaseOversamplerTest.cpp
        tests/KeysRoutingTailTest.cpp
        tests/M5T7InfrastructureTest.cpp
        tests/M5T7BoundedAnalysisTest.cpp
        tests/M5SignalPathTest.cpp
        tests/M5RenderCoordinatorTest.cpp
        tests/M5RenderPreparationTest.cpp
        tests/M5CacheRootRollbackTest.cpp
    )
    target_link_libraries(core_dsp_tests
        PRIVATE
            android_daw::core_dsp
            GTest::gtest_main
            Threads::Threads
    )
    target_compile_features(core_dsp_tests PRIVATE cxx_std_20)
    set_target_properties(core_dsp_tests PROPERTIES CXX_EXTENSIONS OFF)
    set(android_engine_dir "${CMAKE_CURRENT_SOURCE_DIR}/../app/src/main/cpp")
    target_sources(core_dsp_tests PRIVATE "${android_engine_dir}/AudioEngine.cpp")
    target_compile_definitions(core_dsp_tests PRIVATE AUDIO_ENGINE_HOST_TEST)
    target_include_directories(core_dsp_tests PRIVATE "${android_engine_dir}" tests/support)
    set(factory_style_dir "${CMAKE_CURRENT_SOURCE_DIR}/../app/src/main/assets/presets/style")
    set(factory_style_fixture "${CMAKE_CURRENT_BINARY_DIR}/FactorySmartReverbPresets.inc")
    add_custom_command(
        OUTPUT "${factory_style_fixture}"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/FactorySmartReverbPresets.py"
            "${factory_style_dir}" "${factory_style_fixture}"
        DEPENDS
            tests/FactorySmartReverbPresets.py
            "${factory_style_dir}/intimate_vocal.json"
            "${factory_style_dir}/vintage_warmth.json"
            "${factory_style_dir}/wide_ambient.json"
        VERBATIM
    )
    target_sources(core_dsp_tests PRIVATE "${factory_style_fixture}")
    target_include_directories(core_dsp_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

    include(GoogleTest)
    gtest_discover_tests(core_dsp_tests)

    # Separate from the existing C++ allocation interposition in core_dsp_tests.
    add_executable(m5_harmonic_returns_rt_tests tests/M5HarmonicReturnsRtSafetyTest.cpp)
    target_link_libraries(m5_harmonic_returns_rt_tests PRIVATE android_daw::core_dsp GTest::gtest_main)
    set_target_properties(m5_harmonic_returns_rt_tests PROPERTIES CXX_EXTENSIONS OFF)
    target_link_options(m5_harmonic_returns_rt_tests PRIVATE
        "LINKER:--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=aligned_alloc,--wrap=posix_memalign"
    )
    gtest_discover_tests(m5_harmonic_returns_rt_tests)
    add_executable(m5_breath_glue_rt_tests tests/M5BreathGlueRtSafetyTest.cpp)
    target_link_libraries(m5_breath_glue_rt_tests PRIVATE android_daw::core_dsp GTest::gtest_main)
    set_target_properties(m5_breath_glue_rt_tests PROPERTIES CXX_EXTENSIONS OFF)
    target_link_options(m5_breath_glue_rt_tests PRIVATE
        "LINKER:--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=aligned_alloc,--wrap=posix_memalign"
    )
    gtest_discover_tests(m5_breath_glue_rt_tests)
    add_executable(m5_keys_routing_tail_rt_tests tests/M5KeysRoutingTailRtSafetyTest.cpp)
    target_link_libraries(m5_keys_routing_tail_rt_tests PRIVATE android_daw::core_dsp GTest::gtest_main)
    set_target_properties(m5_keys_routing_tail_rt_tests PROPERTIES CXX_EXTENSIONS OFF)
    target_link_options(m5_keys_routing_tail_rt_tests PRIVATE
        "LINKER:--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=aligned_alloc,--wrap=posix_memalign"
    )
    gtest_discover_tests(m5_keys_routing_tail_rt_tests)

    # Version-controlled storage witness (not an ordinary CTest; manual dispatch).
    add_executable(m5_storage_witness tests/witnesses/M5StorageWitness.cpp)
    target_link_libraries(m5_storage_witness PRIVATE android_daw::core_dsp)
    target_compile_features(m5_storage_witness PRIVATE cxx_std_20)
    set_target_properties(m5_storage_witness PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(m5_storage_witness PRIVATE -Wall -Wextra -Wpedantic -Werror)

    # Preparation memory witness (not an ordinary CTest; fast-feedback workflow).
    # The annotated translation units are compiled here with category scopes
    # enabled. Their objects precede the core_dsp archive on the link line, so
    # the archive members with the same symbols are never pulled in.
    add_library(m5_preparation_memory_witness_objects OBJECT
        src/m5/M5CacheStore.cpp
        src/m5/M5RenderPreparation.cpp
        src/m5/M5FeatureExtractor.cpp
        src/m5/PitchShiftKernel.cpp
        src/m5/M5RenderWorker.cpp
    )
    target_compile_definitions(m5_preparation_memory_witness_objects
        PRIVATE M5_PREPARATION_MEMORY_WITNESS)
    target_include_directories(m5_preparation_memory_witness_objects
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src/m5)
    target_compile_features(m5_preparation_memory_witness_objects PRIVATE cxx_std_20)
    set_target_properties(m5_preparation_memory_witness_objects PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(m5_preparation_memory_witness_objects
        PRIVATE -Wall -Wextra -Wpedantic -Werror)

    add_executable(m5_preparation_memory_witness
        $<TARGET_OBJECTS:m5_preparation_memory_witness_objects>
        tests/witnesses/M5PreparationMemoryWitness.cpp
        "${android_engine_dir}/AudioEngine.cpp"
    )
    target_compile_definitions(m5_preparation_memory_witness
        PRIVATE M5_PREPARATION_MEMORY_WITNESS AUDIO_ENGINE_HOST_TEST)
    target_include_directories(m5_preparation_memory_witness
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/m5 "${android_engine_dir}" tests/support)
    target_link_libraries(m5_preparation_memory_witness
        PRIVATE
            android_daw::core_dsp
            Threads::Threads)
    target_compile_features(m5_preparation_memory_witness PRIVATE cxx_std_20)
    set_target_properties(m5_preparation_memory_witness PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(m5_preparation_memory_witness
        PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
